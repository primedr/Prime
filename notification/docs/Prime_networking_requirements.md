# Prime networking: requirements

Draft for review · Revision 12 · Dec 16, 2026

The design that meets these requirements is `Prime_networking_design.md`, and the work is ordered in `Prime_networking_implementation_plan.md`. Appendix A lists findings in the current code that affect them.

---

## 1. Purpose and model

Each Prime instance in an application is a data store: packages are published on carriers and topics, delivered to receivers, and kept in history so any part of the application can read current values. Today that store is local to one process.

Networking lets an application **share** chosen carriers with the stores of other applications. A package published on a shared carrier also appears in every other store that shares that carrier, under the same carrier and topic, exactly as if it had been published there.

The model follows the principle Prime already uses locally: **a notification is sent without regard to who is listening.** Application notifications are never addressed to a store, and their delivery never depends on which stores exist. The one place Prime learns which other stores exist is its internal start-up protocol, which needs to find someone to get current values from.

In short:

- Carriers are local by default. A carrier registered as shared sends to the network and accepts from it.
- Every package a store publishes goes through the store's transport. The default `local_transport` delivers locally, exactly as Prime does today. Registering a `remote_transport` delivers locally and also shares with other stores.
- Prime never sets up networking. The application derives its own class from `remote_transport` and supplies the part that connects, moves frames and, if wanted, encrypts them. The transport also carries the sharing settings and, optionally, an authenticator that proves frames come from a trusted sender.
- Every store keeps each topic's history in timestamp order, so stores that have received the same packages hold the same history and the same current values.
- When a store starts or reconnects, an internal protocol discovers the other stores, and each shared carrier gets its current values from the oldest store that shares it.

## 2. Terminology

| Term | Meaning |
| --- | --- |
| Store | One `prime::notification` instance: its carriers, topics, receivers and history. |
| Node | A process taking part in sharing, identified by a node id. |
| Shared carrier | A carrier registered as shared. Only shared carriers send packages to, or accept packages from, the network. |
| Origin | The node id of the node that first published a package. |
| Package id | A number identifying a package uniquely within its origin, used to drop duplicates. |
| Timestamp | The time a package was first published, in microseconds. History is ordered by it. |
| Frame | One package turned into bytes for the network: a short prefix, the envelope, and the authentication code if the transport has an authenticator. The transport moves it as one block of bytes. |
| Transport | The object every published package goes through. `local_transport` (the default) delivers locally; a `remote_transport` delivers locally and shares with other stores. |
| Remote transport | Prime's sharing transport. The application derives from it and implements how frames are sent; it carries the sharing settings and optionally an authenticator. |
| Authenticator | An optional object, attached to a remote transport, that adds a code to each outgoing frame and checks it on incoming frames. |
| Timestamper | An optional object giving Prime the current time. |
| `prime.link` | Prime's internal shared carrier for discovery, synchronisation and heartbeats. |
| `prime.status` | A local carrier on which Prime publishes sharing events. Never shared. |
| Peer | Another store found through discovery. Presence is tracked per store, never per carrier. |
| Source of truth | For one carrier, the oldest store that shares it. |

## 3. Principles

1. **P1 Opt-in.** An application that never registers a transport sees no change in behaviour, speed or API use.
2. **P2 Application-neutral.** Prime never knows what a topic or payload means.
3. **P3 Same model locally and remotely.** A shared package arrives as an ordinary package on an ordinary carrier.
4. **P4 Publish without knowledge of listeners.** Application notifications are never addressed to a store, expect no reply, and don't depend on which stores exist. Only the start-up protocol learns which stores exist.
5. **P5 The application owns networking.** Prime never opens connections, chooses addresses or encrypts. The transport does all of that.
6. **P6 Standard C++17 only.** No platform APIs and no third-party dependencies in the libraries.
7. **P7 Convergent by timestamp.** Stores that have accepted the same packages hold them in the same order and report the same current values.
8. **P8 Fail safe, never fatal.** Bad input, failed authentication, lost connections and full queues are reported as events and survived.
9. **P9 Small API.** Sharing adds as few calls as possible; everything else happens in the background on Prime's own threads.

## 4. API summary

The whole addition to `notification`:

```cpp
bool carrier_register(const std::string& car, carrier_options opt = {});   // changed: opt.shared
void timestamper_register(std::shared_ptr<timestamper> ts);
void timestamper_unregister();
bool transport_register(std::shared_ptr<transport> t);           // replaces the default local transport
bool transport_unregister(const std::shared_ptr<transport>& t);  // back to the local transport
```

Plus the classes:
- in `prime_notification`: `transport` (abstract), `local_transport` (the default), `remote_transport` (sharing; the application derives from it), and `delivery_target`, the small interface a notification instance gives its transport;
- in `prime_core`: `timestamper`, `authenticator`, `transport_settings`, and the ready-made `hmac_authenticator`.

The peer list is read from the remote transport: `remote_transport::peers()`.

## 5. Responsibilities

| Concern | Prime provides | The application provides |
| --- | --- | --- |
| What is shared | The `shared` carrier option | Which carriers to share |
| Networking | `transport`, `local_transport`, `remote_transport`, and a loopback remote transport for tests | Its own transport: connecting, addresses, reconnecting, encryption, topology |
| Trust | The `authenticator` interface and `hmac_authenticator` | Whether to use one, and the token |
| Time | The `timestamper` interface and the system clock default | Optionally a better time source |
| Payloads | `prime::value`, built-in codecs and a codec registry | Codecs for its own types, or sending `prime::value` |
| Consistency | Header identity, timestamp order, hybrid clock, duplicate removal | How to present concurrent changes |
| Start-up | Discovery, synchronisation, heartbeats, peer list | Timings, if the defaults don't suit |

---

## 6. Requirements

Must: required for version 1. Should: wanted in version 1.

### 6.1 Notification changes (N)

**N1. Header identity.** *(Must)*
`pkg_header` gains `origin` (node id string), `run` and `id` (together unique per origin across restarts), a numeric timestamp in microseconds beside the existing string, and `flags`. They are preserved through forward, dispatch and history.

**N2. RTTI-free type identity.** *(Must)*
`pkg_header::type_` (a `std::type_index`) is replaced by `prime::any`'s compile-time `type_token`, so payload types can be identified without RTTI and looked up in the codec registry.

**N3. Carrier options.** *(Must)*
`carrier_register(car, carrier_options opt = {})` replaces the current signature. `carrier_options` holds `shared`, false by default. Existing calls are unchanged and register local carriers.

**N4. History in timestamp order.** *(Must)*
Each topic's history is kept in timestamp order, ties broken by origin, then run, then id. `history_last` returns the newest. `history_limit` trims the oldest. For packages published locally, timestamp order and publish order are the same, so existing behaviour is unchanged.

**N5. Late arrivals.** *(Must)*
A package older than its topic's current value is inserted into history in its place, never becomes `history_last`, and is still delivered to receivers with the `late` flag set, so receivers that care only about current values can ignore it. A newer package is always delivered and becomes current, however late it arrives.

**N6. Timestamper.** *(Must)*
`prime_core` defines an abstract `timestamper` returning microseconds since the Unix epoch. The default uses the system clock as today. `timestamper_register` replaces it and `timestamper_unregister` restores the default. Notification stamps every package from it, and sharing uses it for its timers. A timestamper must be thread-safe, must not throw, and should be cheap.

**N7. Defined local delivery order.** *(Must)*
The rule for delivery order on one carrier, including how `forward` relates to earlier `dispatch` calls, is written down and tested.

**N8. Removing a topic's value.** *(Must)*
No special call. An application marks a value as gone by publishing an empty package on the topic; it is ordered, shared and synchronised like any other value. The user guide describes this convention.

### 6.2 Serialization (S)

**S1. `prime::value`.** *(Must)*
A tree value type in `prime_core`: null, bool, int64, double, string, bytes, array, or string-keyed map, with throwing and non-throwing accessors. Usable without networking.

**S2. CBOR and JSON.** *(Must)*
`prime::value` converts to and from CBOR (RFC 8949, deterministic encoding) and JSON (lossless: large integers, bytes, and whole numbers versus decimals all survive a round trip). Both are written without dependencies. The transport's settings choose which one frames use; receivers decode either.

**S3. Payload codecs.** *(Must)*
A registry maps a payload type to a stable wire name and back, with encode and decode functions through `prime::value`. Built-in codecs: empty, bool, fixed-width integers, float, double, `std::string`, bytes, and `prime::value`. Registering a type or name twice is refused.

**S4. Frame format.** *(Must)*
Every frame starts with a fixed prefix (magic, format version, encoding), followed by the envelope (header fields, carrier, topic, wire name, payload) and, if the transport has an authenticator, its code. Unknown envelope fields are ignored, so newer versions can add fields.

**S5. Decode limits and failures.** *(Must)*
Everything from the network is untrusted. Decoders enforce limits on size, nesting depth, string length and item count, never throw, and report failures as events. A package with no codec on either side is dropped and reported.

### 6.3 Transport, settings and authenticator (T)

**T1. Transport class.** *(Must)*
`prime_notification` defines an abstract `transport` that every published package goes through: `forward(package)` delivers in the caller's thread and `dispatch(package)` delivers on the carrier's thread. A notification instance attaches its transport to itself through `delivery_target`, a small interface for delivering into carriers, so the transport needs no special access to `notification`.

**T1a. Local transport.** *(Must)*
`local_transport` is the default transport. It delivers exactly as Prime does today and has no other behaviour. `transport_unregister` returns to it.

**T1b. Remote transport.** *(Must)*
`remote_transport` delivers locally like `local_transport` and also shares packages on shared carriers. The application derives from it and implements `send(frame)` (must not block), `max_frame_size()`, `encrypted()` and optionally `ordered()`, and reports `opened()`, `closed()`, `received(frame)` and `error(code, text)` through protected calls, from any thread. The derived class owns connecting, addresses, reconnecting, encryption and topology.

**T2. Transport settings.** *(Must)*
A remote transport carries the sharing settings, with documented defaults: node id (random if empty; a stable device id, unique per store), whether this store is the session's source of truth, frame encoding (CBOR or JSON), queue size, decode limits, discovery window, heartbeat interval, peer timeout, synchronisation timeout and duplicate-memory duration. Prime reads them when the transport is registered and refuses the registration if they are invalid.

**T3. Authenticator on the transport.** *(Must)*
`prime_core` defines an abstract `authenticator` (code size, sign, verify). An application may attach one to its remote transport. Prime then signs every outgoing frame before `send` and verifies every incoming frame before accepting it; frames that fail are dropped and reported. With none attached, frames carry no code and Prime accepts whatever the transport delivers.

**T4. Ready-made HMAC authenticator.** *(Should)*
`hmac_authenticator`, built from a token string, signs frames with HMAC-SHA256 truncated to 16 bytes, using a key derived once from the token with PBKDF2 (200,000 iterations, fixed: about 0.3 s once on a desktop, longer on a phone). SHA-256, HMAC and PBKDF2 are implemented without dependencies. The token is never sent and never written to logs, history or events.

**T5. Registration and lifetime.** *(Must)*
`transport_register` replaces the local transport; registering a remote transport starts sharing. `transport_unregister` returns to the local transport and, for a remote transport, stops sharing (announcing that the store is leaving). Version 1 takes one registered transport at a time. Swapping is safe while other threads publish: a publish already in progress finishes on the transport it started with. After unregistering, or if the store is destroyed, reports from the transport are ignored and no callback reaches the application.

**T6. Connection state comes from the transport.** *(Must)*
`opened()` starts discovery and synchronisation and sends queued packages. `closed()` makes shared publishes queue. An application pausing in the background closes its transport and reopens it on return; Prime then rediscovers and catches up.

**T7. Encryption belongs to the transport.** *(Must)*
Prime contains no encryption. `encrypted()` is reported in events so an application can see whether frames are protected.

**T8. Loopback transport.** *(Must)*
A ready-made remote transport connecting several stores in one process, for tests and examples, able to add delay, drop, duplicate and reorder frames, disconnect a store, and run deterministically under test control.

### 6.4 Sharing behaviour (L)

**L1. Sending.** *(Must)*
Every package published on a shared carrier is published locally as today and also sent to the network. Whether a package is shared is decided only by its carrier. The return value of `forward` and `dispatch` describes local delivery only.

**L2. Receiving.** *(Must)*
For each frame, a store checks the prefix, verifies the authentication code if the transport has an authenticator, decodes within limits, and drops it if it came from this node, was already seen, is for a carrier not shared here, or has no codec. Otherwise it is dispatched into the local carrier with its original header. Nothing is sent back to the sender.

**L3. Order.** *(Must)*
Packages from one origin on one carrier keep their publish order if the transport delivers in order. Across origins, history order is timestamp order.

**L4. Hybrid logical clock.** *(Must)*
On shared carriers, a node never stamps a package earlier than the newest timestamp it has seen on that carrier, so a reply always sorts after the package it answers, even when clocks disagree.

**L5. Offline queue.** *(Must)*
While the transport is closed, or a carrier is still synchronising, shared publishes are delivered locally and queued for the network, then sent in order. The queue is bounded; when full, the oldest is dropped and reported. Before a transport is registered, nothing is queued.

**L6. Events.** *(Must)*
Prime publishes sharing events on the local carrier `prime.status`: transport opened, closed and error; discovery started and finished; peers joining, leaving and dropping; synchronisation started and finished per carrier; packages dropped with the reason; send failures; offline queue full. Events never contain authenticator secrets.

**L7. Bounded queues.** *(Must)*
Every sharing queue is bounded by the transport's settings.

### 6.5 Start-up and presence (D)

**D1. `prime.link`.** *(Must)*
An internal shared carrier used only by Prime for discovery, synchronisation requests and replies, heartbeats and leaving. Its frames go through the same transport and authenticator as any other.

**D2. Discovery.** *(Must)*
When the transport opens, the store announces itself with its node id and start time; every store that hears it replies. The initial discovery phase ends after the configured window (default 2 seconds); if nobody has replied by then, the store treats itself as first.

After that, discovery continues in real time for as long as sharing runs. A store keeps answering announcements, and adds any peer it hears from later, through a late reply, a heartbeat or a new store announcing itself. When a peer is found later, every shared carrier that found no one to synchronise with tries again with that peer, so a slow network delays catching up but never loses it.

**D3. Source of truth.** *(Must)*
For each shared carrier, a store marked as the session's source of truth if there is one (the oldest of them if several), otherwise the oldest store (earliest start time, then node id). A source found after start-up is asked for anything newer than what each carrier holds. Being a source decides where synchronisation pulls from; it doesn't override newer packages from other stores.

**D4. Carrier synchronisation.** *(Must)*
After discovery, and whenever a carrier is registered as shared later, each shared carrier asks the oldest peer for current values newer than those it holds, topic by topic (and for topics it doesn't hold). Values come from the peer's history. A peer with nothing to offer (it doesn't share the carrier, keeps no history for it, or holds no values yet) says so, and the carrier asks the next oldest; if none has anything, the carrier is synchronised with nothing. Replies are ordinary packages on the carrier with their original headers, marked as replies for the requester; other stores ignore them. The carrier's own publishes are queued until it is synchronised.

**D5. Peer list.** *(Must)*
`remote_transport::peers()` returns the stores currently known: node id, start time, last heard. Changes raise events. It is informative only.

**D6. Heartbeats and leaving.** *(Must)*
Each store sends a heartbeat at the configured interval. A peer not heard from within the timeout is dropped. A store announces leaving when its transport is unregistered.

**D7. Reconnecting and restarting.** *(Must)*
When the transport reopens, discovery and synchronisation run again from the newest values held. Stores have no saved state, so a restarted store starts empty and synchronises like a new one, receiving back the values it published before restarting. A synchronisation that failed because a store didn't answer in time is retried while other stores are known.

**D8. Documented limit.** *(Must)*
Synchronisation is one way. Changes made only in a group of stores that worked apart from the oldest store are not pulled into it. The user guide states this.

### 6.6 Integration (I)

**I1. Threading.** *(Must)*
Sharing runs on Prime's own threads. Receivers run on Prime's threads as today. The user guide shows applications whose UI or engine must be touched on one thread how to pass packages to it.

**I2. No exceptions.** *(Must)*
New calls return `bool` and report details as events; nothing throws across the API.

**I3. Versioning.** *(Should)*
The frame format carries a version; a receiver reads frames one format version older than its own.

### 6.7 Build and performance (B)

**B1. Platforms.** *(Must)*
`prime_core` and `prime_notification` build with CMake for macOS, Linux, Windows, iOS and Android, as today.

**B2. Optional sharing.** *(Must)*
Sharing is built into `prime_notification` and costs nothing until a transport is registered. A CMake option, `PRIME_NETWORKING`, leaves it out; `transport_register` then returns false.

**B3. Throughput.** *(Must)*
At least 10,000 small shared packages a second between two stores over loopback on a desktop, with under 1 ms added latency at p99.

**B4. No local regression.** *(Must)*
Existing notification benchmarks get no more than 2% slower when no transport is registered.

### 6.8 Verification (V)

**V1. Unit tests.** *(Must)*
Catch2 tests for every requirement above, including: two and three stores sharing; local carriers never leaving; authentication accepted and rejected; duplicates and own packages dropped; timestamp order, late arrivals and convergence; the hybrid clock; the offline queue; decode limits; CBOR and JSON frames; transport lifetime; discovery, synchronisation from the oldest store with fallback, heartbeats and the peer list; reconnect and restart.

**V2. Sanitizers.** *(Should)*
The suite runs under address, undefined-behaviour and thread sanitizers.

**V3. Examples and guides.** *(Must)*
Examples in the style of the existing ones (basic sharing, a late joiner, reconnecting, authentication, performance). A networking user guide covering the API, a basic transport and a basic authenticator with how to make each more secure, and taking delivery on the application's own thread. The notification guide updated for the changes in 6.1.

---

## 7. Deferred and removed

**Removed** (not planned): polled carriers and polled sharing; public carrier taps; a `topic_remove` call (empty packages do the job, N8); public `forward`/`dispatch` of a whole package (internal only); suspend and resume calls (the transport closing and opening does the job, T6); per-carrier switches for late delivery and the hybrid clock; result-code enums.

**Deferred** (possible later): header metadata; history queries by time; export and import; custom frame encodings; schema evolution helpers and compression; splitting large payloads; ephemeral topics; several transports at once and a reference TCP transport; HMAC freshness window and token change-over; metrics and a log hook; fuzzing, soak tests and WebAssembly; two-way synchronisation.

## 8. Out of scope

- Addressing application notifications to particular stores, acknowledgements and delivery reports.
- Connections, addresses, discovery of hosts on a network, NAT traversal, relays, encryption, keys and certificates: all belong to the application's transport.
- Language bindings and engine integrations.
- Domain rules such as ownership and roles; applications express them with separate carriers.
- Merging concurrent edits inside one value.

## 9. Decisions

1. Frame encoding is CBOR or JSON, chosen in the transport's settings; BSON and protobuf were rejected (size; schema and dependency).
2. No host and no sequence numbers: per-origin order plus timestamp order.
3. `prime::value` lives in `prime_core`.
4. A carrier decides whether it is shared; there is no per-publish flag.
5. Senders don't know their receivers; only the start-up protocol knows which stores exist.
6. Time comes from a pluggable timestamper.
7. A hybrid logical clock always applies on shared carriers.
8. Late arrivals are always delivered, flagged `late`.
9. Start-up: discovery per store, synchronisation per carrier from the oldest store.
10. The application sets up networking; settings and the optional authenticator belong to the remote transport.
11. Prime ships `hmac_authenticator` as its ready-made authenticator.
12. New calls return `bool`; details go out as events.
13. Discovery continues in real time after the initial window (default 2 seconds); a peer found later triggers synchronisation for carriers that had no one to synchronise with.
14. **All delivery goes through a transport.** `notification` hands every published package to its current transport. `local_transport` is the default and does what Prime does today; `remote_transport` adds sharing and is what the application derives from. `notification` reaches carriers for its transport only through `delivery_target`, with no friend classes. Sharing sends a package when it is published, not after local delivery, so carriers need no sharing hook.

---

## Appendix A. Findings in the current code

- `pkg_header::type_` uses RTTI (N2).
- A `forward` can be delivered ahead of earlier `dispatch` calls on the same carrier (N7).
- History is appended in arrival order (N4).
- Timestamps are formatted strings only (N1, N6).
- `prime_notification.h` includes `<format>`, a C++20 header, though Prime targets C++17; `prime_topic.h` and `prime_carrier.h` miss standard includes. The library doesn't build with GCC.
- `notification::thread_entry` can lose a dispatched package when the carrier lock is busy.
- `topic::notify` stops calling receivers after one throws, contrary to the user guide.
- Template `forward` and `dispatch` look up carriers without the lock and always return `true`.
- `topic::notify` holds its lock while calling receivers, so a receiver unbinding itself deadlocks.
