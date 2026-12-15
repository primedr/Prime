# Prime networking: requirements

Draft for review · Revision 7 · Dec 14, 2026

Appendix A lists findings in the current Prime code that affect these requirements. The design that meets them is `Prime_networking_design.md`, and the work is ordered in `Prime_networking_implementation_plan.md`.

---

## 1. Purpose and model

Each Prime instance in an application is a data store: packages are published on carriers and topics, delivered to receivers, and kept in history so any part of the application can read current values. Today that store is local to one process.

Networking lets an application **share** chosen packages with the data stores of other applications. A shared package appears in every other store that accepts it, under the same carrier and topic, exactly as if it had been published there.

The model follows the principle Prime already uses locally: **a notification is sent without regard to who is listening, and the sender has no knowledge of who is listening.** Application notifications are never addressed to a store, and their delivery never depends on which stores exist. Each receiving store decides for itself what to accept. The one place Prime learns which other stores exist is its internal start-up protocol, which needs to find someone to synchronise with (D2).

In short:

- Sharing is off by default. Only carriers registered as shared send packages to the network.
- A carrier can be shared only if it was registered as shared. Carriers are local by default.
- Prime never sets up networking. The application supplies a transport object that connects, moves frames and, if wanted, encrypts them. Prime only hands it frames and is told when frames arrive and when the connection opens or closes.
- Authentication is optional and pluggable. With none registered, Prime accepts whatever the transport delivers. Prime ships one ready-made authenticator, built from a shared token, for transports that don't check who is sending.
- Every store keeps packages in timestamp order, so stores that have received the same packages hold the same history and the same current values.
- When a store starts or reconnects, an internal protocol on the `prime.link` carrier discovers the other stores. Each shared carrier then requests its own current values from the oldest store that shares it, and only then sends its own shared notifications.
- How bytes move between stores, and how they are protected on the way, is the job of the transport and the application, not Prime.

## 2. Terminology

| Term | Meaning |
| --- | --- |
| Store | One `prime::notification` instance: its carriers, topics, receivers and history. |
| Node | A process with one or more stores taking part in sharing. It is identified by a node id. |
| Shared package | A package published on a shared carrier, which goes to the network as well as to the local store. |
| Shared carrier | A carrier registered as shared. Only shared carriers send packages to, or accept packages from, the network. |
| Pluggable service | A small abstract class Prime defines and the application may implement and register, such as the timestamper, transport or authenticator (section 5.1). |
| Authentication code | An optional value carried by every frame, produced and checked by the registered authenticator (A1). |
| Origin | The node id of the node that first published a package. |
| Package id | A number that identifies a package uniquely within its origin, used to drop duplicates. |
| Timestamp | The time a package was first published, in microseconds. Stores order history by it. |
| Codec | The encoder and decoder for one payload type. |
| Encoding | The layout of a whole frame, such as CBOR or JSON. |
| Frame | One package turned into bytes, ready to go over the network: a short prefix, the header, the payload and, if an authenticator is registered, its code. Prime hands each frame to the transport as one block of bytes; how the transport splits or wraps it into network packets is its own business. A package normally becomes one frame; only a very large payload is split into several (F2). |
| Transport | The component that moves frames between nodes. It decides the topology: broadcast, relay server or direct links. |
| `prime.link` | Prime's internal shared carrier for discovery, synchronisation, heartbeats and leaving. Applications don't publish on it. |
| Peer | Another store (application) found through discovery. Presence is tracked per store, never per carrier. |
| Source of truth | For one carrier, the oldest store that shares it. A shared carrier gets its current values from it. |

## 3. Principles

Every requirement is held to these rules.

1. **P1 Opt-in.** An application that never shares sees no change in behaviour, speed or API. Core additions are small, and their defaults keep today's semantics.
2. **P2 Application-neutral.** Prime never knows what a topic or payload means.
3. **P3 Same model locally and remotely.** A shared package arrives as an ordinary package on an ordinary carrier. Receivers and history can't tell where it came from unless they read the header.
4. **P4 Publish without knowledge of listeners.** Application notifications are published without knowledge of who is listening. They are never addressed to a particular store, no reply is expected, and their delivery never depends on which stores exist. Each receiver decides alone whether to accept. Only Prime's internal start-up protocol (D) learns which stores exist, and only so that a starting store can synchronise.
5. **P5 Bring your own transport.** Prime frames and checks packages; moving bytes is a pluggable interface. The transport decides how frames reach other nodes. No sockets are needed inside the libraries.
6. **P6 Standard C++17 only.** No platform APIs and no third-party dependencies in the libraries. Type identity stays independent of RTTI.
7. **P7 Convergent by timestamp.** Any two stores that have accepted the same packages hold them in the same order and report the same current value for every topic, without coordinating.
8. **P8 Fail safe, never fatal.** Bad input, unknown types, failed authentication, lost connections and full queues are reported locally and survived. They never crash a node or corrupt history.
9. **P9 Networking and protection belong to the application.** Prime never opens connections, chooses addresses or encrypts. The application's transport does all of that (T1). Authentication is optional (A1); Prime offers a ready-made authenticator but requires none.
10. **P10 Testable without a network or a clock.** Any number of stores can share in one process, with time supplied by the test.

## 4. Conventions

- **Must**: required for version 1. **Should**: wanted in version 1, and can slip only by explicit decision. **May**: optional. **Later**: not in version 1, but the version 1 design must not prevent it.
- Ids are stable for review: N (core notification), S (serialization), L (sharing), D (start-up, discovery and presence), A (security), F (flow control), T (transport), I (integration and API), O (observability), B (build, platforms and performance), V (verification).

## 5. Responsibilities

| Concern | Prime provides | The application provides |
| --- | --- | --- |
| What is shared | A shared flag on carrier registration, off by default | Which carriers to share |
| Who may take part | An optional authenticator interface, and a ready-made HMAC authenticator | Connection security in its transport, or a registered authenticator |
| Payloads | A codec registry, built-in codecs and `prime::value` | Codecs for its own types, or a mapping onto `prime::value` |
| Order and consistency | Origin, id and timestamp on every package; history in timestamp order; duplicate removal | How to present concurrent changes |
| Start-up | Discovery, synchronisation from the oldest store, a peer list, heartbeats and leave announcements on `prime.link` | Discovery and heartbeat timings |
| Persistence | Export and import of history | File locations, backups and when to save |
| Transport | The abstract `prime::transport` class, loopback for tests, and a reference transport | Its own transport: connecting, addressing, reconnecting, encryption and topology |
| Protection | Nothing beyond optional frame authentication | Encryption, keys, certificates and control of the network, all within its transport |
| Observability | Local events, metrics and a log hook | Dashboards and where logs go |
| Bindings | A C++ API designed so a C wrapper is thin | Language bindings and engine integrations |

---

### 5.1 Pluggable services

Prime defines a few small abstract classes. The application implements and registers its own where it wants different behaviour. Each has a default where a sensible one exists.

| Service | Purpose | Default | Requirement |
| --- | --- | --- | --- |
| `prime::timestamper` | Where time comes from | System clock | N12 |
| `prime::transport` | Connecting, moving frames, encryption. Registering one turns sharing on | None: no transport means no networking | T1 |
| Encodings | How frames are laid out | CBOR, with JSON also built in | S10 |
| `prime::authenticator` | Proving frames come from a trusted sender | None; a ready-made HMAC authenticator is available | A1 |

All services work the same way. The interfaces live in `prime_core`. Each is registered with a notification instance through a matching pair of calls, for example `timestamper_register` and `timestamper_unregister`, `transport_register` and `transport_unregister`, `authenticator_register` and `authenticator_unregister`. Unregistering returns to the default. Every service must be safe to call from the threads stated in its requirement, must not throw across Prime's API, and is held by shared pointer so its lifetime is clear.

## 6. Requirements

### 6.1 Core notification additions (N)

Each of these is useful without sharing, for tests, tooling and game loops, and each defaults to today's behaviour (P1).

**N1. Header identity fields.** *(Must)*
`pkg_header` gains `origin` (node id string, empty means this process), `id` (unique per origin, assigned on first publish) and a numeric timestamp (microseconds since the Unix epoch) beside the existing string. Package ids stay unique across restarts of the same node, for example by combining a per-run value with a counter, so duplicates are never confused with new packages. All of these are preserved unchanged through forward, dispatch, history, export and import.

**N2. Header metadata.** *(Must)*
`pkg_header` gains a small string-to-string map (`meta`) for application tags. Prime carries and stores it but never interprets it. Keys starting with `prime.` are reserved for Prime. Keys and values are strings only: metadata is for small tags such as request ids, priorities or labels, and anything structured belongs in the payload. The total size of the map is limited by configuration (S5).

**N3. Carrier tap.** *(Must)*
One callback can be bound to every topic on a carrier, or to every topic that matches a prefix. Taps receive packages in the same order as topic receivers. They unbind like any other binding, through tracked receivers, `unbind` and `unbind_all`. Taps follow the same re-entrancy rule as receivers: a tap must never call `forward` on its own carrier.

**N4. Publish with an existing header.** *(Must)*
`forward` and `dispatch` gain overloads that take a complete header, so a received or imported package enters a carrier exactly as it was sent. These overloads never reassign the origin, id or timestamp.

**N5. Polled carriers.** *(Must)*
A carrier can be created with no background thread. `dispatch` then only queues, and the application calls `pump(carrier, max)` to deliver on its own thread. UI frameworks and game loops whose objects may only be touched on one thread need this.

**N6. History in timestamp order.** *(Must)*
Each topic's history is kept in timestamp order, not arrival order. A package that arrives late with an earlier timestamp is inserted in its place. Equal timestamps are ordered by origin, then by package id, so every store breaks ties the same way. `history_last` returns the package with the latest timestamp. When `history_limit` trims a topic, the earliest packages by timestamp are removed. For packages published locally with today's API, timestamp order and publish order are the same, so existing behaviour is unchanged.

**N7. History queries by time.** *(Must)*
`history_since(carrier, topic, timestamp)` returns a topic's packages after a given time. A carrier-wide variant returns all of a carrier's topics in timestamp order.

**N8. RTTI-free payload type identity.** *(Must)*
Today `pkg_header::type_` is a `std::type_index` from `typeid`, which breaks the RTTI-independence that `prime::any` was built for and can't be serialized. The header must carry `prime::any`'s compile-time type token instead, or as well. The codec registry (S1) is keyed by that token.

**N9. Defined local delivery order.** *(Must)*
Today a `forward` on a carrier can be delivered ahead of packages an earlier `dispatch` left in that carrier's queue. The local order rule must be written down and tested, so that receivers and history see a predictable order.

**N10. Topic removal.** *(Should)*
`topic_remove(carrier, topic)` publishes a removal marker (a tombstone) that is delivered, recorded, and shared on a shared carrier, like any package. In timestamp order, a removal hides every earlier package on that topic, even one that arrives after the removal, and only a package stamped after the removal brings the topic back. Every store therefore agrees on whether a topic exists. Without this, removed entities stay in history and in catch-up for good.

**N11. Receiver error reporting.** *(Should)*
Today an exception thrown in a receiver is swallowed silently. As an option, Prime can publish it on a system carrier with the carrier, topic and message. The default stays silent.

**N12. Timestamper.** *(Must)*
`prime_core` defines an abstract `prime::timestamper` class that returns the current time in microseconds since the Unix epoch. `prime_notification` gets every header timestamp from it, and the string timestamp is formatted from that number. The default timestamper uses the same system clock calls notification uses today, so behaviour is unchanged unless an application registers its own.

An application can register its own timestamper with a notification instance, so time can come from wherever it trusts: an internet time library, its own server, a transport's relay, or a time sync it builds itself. Tests and simulations register a controllable timestamper (P10). The sharing module's timers use the same timestamper.

A timestamper must be safe to call from any thread, must not throw, and should be cheap, because it is called for every package. Prime does not assume its time never goes backwards; ordering rules on top of it (Q2) handle that.

### 6.2 Payload serialization (S)

`prime::any` payloads stay as they are for local use. Only packages that are shared or exported need a codec.

**S1. Codec registry.** *(Must)*
An encoder and decoder can be registered for each payload type. A codec is keyed by the type token (N8), has a stable wire name so two builds agree, and has a codec version. Registering two codecs for one type or one wire name is reported as an error. Built-in codecs cover empty payloads, bool, the fixed-width signed and unsigned integers, float, double, `std::string`, raw bytes (`std::vector<uint8_t>`) and `prime::value`.

**S2. Tree value type.** *(Must)*
`prime::value` can hold null, bool, int64, double, string, bytes, an array of values, or a string-keyed map of values. It has a built-in codec. Its accessors include non-throwing forms. Most applications can share only this type and never write a codec.

`prime::value` lives in `prime_core`, so any Prime application can use it without sharing: for configuration, for reading and writing JSON, or as a mixed-type payload in ordinary local notifications. The user guide shows it as the preferred replacement for `std::map<std::string, std::any>` payloads.

**S3. Frame format.** *(Must)*
Every frame starts with a small fixed prefix: a format version and an encoding id (S10). After the prefix comes one envelope: the header fields from N1, N2 and N8, carrier, topic, payload wire name, codec version, and payload bytes, laid out by the frame's encoding, followed by an authentication code if an authenticator is registered (A1). Decoders ignore optional fields they don't know, so newer senders can add fields. Any frame can be rendered as JSON for logs and debugging, whatever encoding it was sent in (Should).

**S4. Failure is reported, never fatal.** *(Must)*
A payload with no codec, or bytes that fail to decode, is dropped with a local error event (L10), and processing carries on.

**S5. Decode limits.** *(Must)*
Everything that arrives from the network is untrusted. Decoders enforce configurable limits on frame size, nesting depth, string and byte length, collection size and metadata size. A frame that breaks a limit is dropped and reported locally.

**S6. Conversion between `prime::value`, JSON and CBOR.** *(Should)*
`prime::value` converts to and from JSON text and CBOR, in `prime_core`. Debugging, configuration, tools and the JSON rendering of frames (S3) all use this.

**Placement.** The codec registry (S1), the built-in codecs, and the JSON and CBOR encodings (S10) live in `prime_core` or `prime_notification`, so export and import (N13) work without sharing.

**S7. Deterministic encoding.** *(Should)*
The same value always encodes to the same bytes, for example with map keys in sorted order. Tests, hashing and duplicate checks rely on this.

**S8. Payload schema evolution.** *(Should)*
A decoder is told which codec version produced the bytes it receives, so an application can read older payloads. The user guide gives advice on evolving types that are sent as `prime::value`.

**S9. Compression.** *(May · Later)*
A compression hook per frame or per codec, off by default. Frame compression runs after encoding; the authentication code (A1), if any, is computed last, over the frame as handed to the transport.

**S10. Selectable encodings.** *(Must)*
How frames are encoded is a pluggable interface. Prime ships two encodings, written without third-party dependencies:
- **CBOR** (RFC 8949), compact and binary, using its deterministic encoding rules (S7). This is the default.
- **JSON**, human-readable. 64-bit integers that JSON readers can't hold exactly are sent as strings, raw bytes as base64, and whole numbers and decimals are kept apart by a fixed rule, so a round trip through JSON loses nothing.

Applications can register their own encodings under their own ids. Because senders don't know their receivers (P4), nothing is negotiated: the sending application chooses the encoding, and every frame names its encoding in its prefix. A receiver decodes any encoding it has registered and drops, with a local event, any frame in an encoding it doesn't have. Exports (N13) choose their encoding separately.

Frames pass through these layers, each of them optional except encoding:

```
package → encoding (S10) → compression (S9) → authentication code (A1, optional) → transport (the application's: may encrypt)
```

**N13. Export and import.** *(Must)*
`history_export` and `history_import` write a carrier's history to a stream and read it back through the codecs, in a chosen encoding. The format has a version header. Import restores every topic's history, in timestamp order, exactly, including origins, ids and timestamps. Authenticator secrets are never exported.

### 6.3 Sharing (L)

Sharing is part of `prime_notification`. Its code only runs once a transport is registered, so an application that never registers one sees no change (P1). A CMake option can leave it out of the build entirely (B2).

**L1. Node id.** *(Must)*
Each node has a node id. By default it is a random 128-bit id, or the application sets one so it survives restarts. The node id is used only as a package's origin. Prime keeps no list of other nodes (P4).

**L2. Shared carriers.** *(Must)*
`carrier_register` gains a shared flag, false by default. A carrier registered without it is local: nothing on it is ever sent, and nothing received for it is ever accepted. On a shared carrier, every package is published locally exactly as today and is also sent to the network. Whether a package is shared is decided only by its carrier; an individual publish can't override it. Anything that should stay local belongs on a local carrier. The return value of `forward` and `dispatch` stays `bool` and describes local delivery only; stores on other nodes are never counted or reported (P4).

**L3. Starting and stopping sharing.** *(Must)*
Sharing starts when the application registers a transport with the notification instance: `pn.transport_register(transport)`, exactly as a timestamper is registered. Registering more transports adds them (T4); `pn.transport_unregister(transport)` removes one, and removing the last stops sharing. Optionally the application registers an authenticator first (`pn.authenticator_register`, A1) and sets the sharing configuration (`pn.network_configure(config)`, I4). No token or address is given to Prime; those belong to the transport.

**L4. Receiving.** *(Must)*
For every frame the transport delivers, the receiving store:
1. decodes it, within the decode limits (S5);
2. drops it, with a local event, if an authenticator is registered and it rejects the frame (A1);
3. drops it, with a local event, if its carrier isn't registered here as shared;
4. drops it if this store has already accepted a package with the same origin and id;
5. drops it if its origin is this node, so a node never accepts its own packages back;
6. otherwise publishes it into the local carrier with its original header (N4), by dispatch or into a polled carrier (N5).

A received package is never sent on again by the receiving store. Prime sends no reply, acknowledgement or rejection to the sender (P4). A dropped package is visible only through the receiver's local events and metrics.

**L5. Order.** *(Must)*
Packages from one origin on one carrier are delivered to receivers in the order that origin published them, as long as the transport delivers them in order. There is no order across different origins beyond timestamps: history is kept in timestamp order (N6), so `history_last` converges (P7) even when packages arrive in different orders at different stores.

**L6. Late arrivals.** *(Must)*
A package newer than a topic's current value is always delivered and becomes `history_last`, however late it arrives.

A package **older** than the topic's current value (a late arrival) is inserted into history at its place in time and does not become `history_last`. By default it is still delivered to receivers, because many packages are informative rather than time-sensitive and receivers expect to be told. Its header carries a `late` flag, so receivers that care only about current values can check it and ignore the package. A carrier option turns delivery of late arrivals off, for carriers that hold only current values; their late arrivals then go into history only.

**L7. Clock skew.** *(Must)*
Timestamps come from each node's timestamper (N12), so ordering is only as good as those clocks. Applications that need closer agreement between nodes register a timestamper that synchronizes time.

On top of whatever timestamper is registered, Prime applies a **hybrid logical clock** rule to shared carriers: a node never stamps a package earlier than the latest timestamp it has seen on that carrier, locally or received. When the timestamper's time is behind, the new timestamp is the latest seen plus the smallest step. This guarantees that a package published in response to another always sorts after it, even when clocks disagree, while timestamps stay close to real time. It is on by default for shared carriers and can be switched off per carrier. The user guide explains the effect of skew and how to choose a timestamper.

**L8. Catch-up.** *(Must)*
A store that starts late, or was disconnected, obtains current values through the start-up protocol (D3 to D9).

**L9. Offline sending.** *(Must)*
Before a transport is registered, or if none ever is, shared carriers behave exactly like local carriers and nothing is queued for the network. Once sharing has started, while the transport is down, shared packages are kept in an outgoing queue, bounded at a size the application sets, and sent in order when it is back. Queued packages can optionally be merged per topic so only the latest is kept. When the queue is full, the oldest packages are dropped with a local event. As a Should, the queue survives an application restart.

**L10. Local events.** *(Must)*
Sharing state is published on a local system carrier (for example `prime.status`), which is never shared, so applications watch it with the same bind API. Events cover the transport opening, closing and failing; suspend and resume; discovery started and finished; synchronisation started and finished per carrier; peers joining, leaving and dropping; packages dropped on receipt, with the reason (failed authentication, carrier not shared here, decode failure, limit exceeded, duplicate, unknown encoding); offline queue full; and errors. Events never include authenticator secrets (A2).

**L11. Suspend and resume.** *(Must)*
`suspend()` announces leaving (D8), then stops sending and receiving cleanly and stops timers. `resume()` restarts them and goes through start-up again (D9) before sending the offline queue. Applications that are paused in the background, such as mobile apps, rely on this.

**L12. Ephemeral packages.** *(Should)*
A shared package can be marked ephemeral. Ephemeral packages are delivered to receivers but not kept in history, not exported and not synchronised at start-up, and they may be merged or dropped under load. Typical uses are cursors, drag positions, typing indicators and high-rate telemetry.

### 6.4 Start-up, discovery and presence (D)

**D1. The `prime.link` carrier.** *(Must)*
The sharing module uses an internal shared carrier, `prime.link`, for discovery, synchronisation requests and replies, heartbeats and leave announcements. Its frames go through the same transport and authenticator as any other. Applications don't publish on it; they see its effects through the peer list (D7) and local events (L10).

**D2. Scope of P4.** *(Must)*
Application notifications never depend on which stores exist (P4). Only discovery and synchronisation learn about other stores, and only to find where to get current values and to keep the peer list.

**D3. Stores and carriers.** *(Must)*
Discovery and presence are per store: whole stores join, leave and drop. Synchronisation is per carrier: each shared carrier is responsible for getting its own current values (D6). Carriers being registered or unregistered are never announced.

**D4. Discovery.** *(Must)*
Sharing starts when a transport is registered (L3). When a transport reports that it has opened, the store publishes a discovery request on `prime.link` with its node id and start time. Every store that hears it replies on `prime.link` with its node id and start time, and adds the newcomer to its peer list. Discovery ends after a configurable waiting time, because a store can't know how many others exist. If nobody replies, the store is the first.

**D5. Source of truth.** *(Must)*
For each shared carrier, the source of truth is the oldest store that shares it: the earliest start time, with ties broken by node id.

**D6. Carrier synchronisation.** *(Must)*
Each shared carrier gets its own current values, independently of the others. When discovery has finished, or later when a carrier is registered as shared after discovery, the carrier sends a synchronisation request datagram on `prime.link`, addressed to the oldest peer by a field in the frame, with the carrier name and the newest timestamp the store holds on that carrier (zero if none). Every store may see the request; only the addressed peer acts on it.
- If that peer shares the carrier, it replies with the current value of every topic on the carrier stamped after that timestamp, plus any removal markers (N10) stamped after it, then sends "synchronisation complete" for that carrier on `prime.link`. The values are sent as ordinary packages on that carrier, with their original headers, marked as synchronisation replies for the requester; other stores ignore them.
- If it doesn't share the carrier, it replies "not shared here", and the carrier asks the next oldest peer.
- If no peer shares the carrier, or there are no peers, the carrier is synchronised with nothing to receive.
- If the peer leaves or drops during synchronisation, the carrier asks the next oldest.

Until a carrier is synchronised, its own shared publishes are delivered locally and queued for the network (L9). Packages received from other stores on that carrier are accepted and merged throughout, since timestamp order (N6) puts them in place. Ephemeral packages (L12) are never synchronised.

**D7. Peer list.** *(Must)*
An API returns the stores this store has found: node id, start time, when each was last heard, and its state. Changes raise local events. The peer list is for information only; delivery of application notifications never depends on it (D2).

**D8. Leaving and heartbeats.** *(Must)*
Leaving and heartbeats are per store, never per carrier. A store announces on `prime.link` that it is leaving when it stops or suspends. Each store sends one heartbeat on `prime.link` at a configurable interval. A peer not heard from within a configurable timeout is marked as dropped, removed from the peer list and reported with a local event.

**D9. Reconnecting.** *(Must)*
After the transport reconnects, or the store resumes, it goes through discovery again, and every shared carrier synchronises again. Each request carries the newest timestamp the carrier already holds, so only what it missed is sent.

**D10. Restarting.** *(Must)*
Stores have no saved state for now. A restarted store starts empty and synchronises like any new store. If the application gives it the same node id as before, peers see it as the same node with a new start time, so it is now the newest store.

**D11. Documented limits.** *(Must)*
Synchronisation flows one way, from the source of truth to the requesting carrier. When two groups of stores have worked apart and reconnect, changes made only in the group without the oldest store are not pulled back into it; they reach other stores only if they are published again. The user guide states this. Two-way synchronisation is Later.

### 6.5 Security (A)

**A1. Optional frame authenticator.** *(Must)*
`prime_core` defines an abstract `prime::authenticator`, registered with `pn.authenticator_register` like the timestamper: it states its code size, produces a code for each outgoing frame, and verifies the code on each incoming frame. With no authenticator registered (the default), frames carry no code and Prime accepts whatever the transport delivers, so keeping outsiders out is entirely the transport's job. With one registered, every frame on shared carriers and on `prime.link` carries a code, and frames that fail verification are dropped with a local event. Captured frames sent again are dropped as duplicates (L4). An authenticator adds most value where the transport doesn't check who is sending, such as broadcast on a local network or an open relay, and where frames pass through a relay that isn't fully trusted, because the code is checked end to end.

**A2. Ready-made HMAC authenticator.** *(Should)*
Prime ships `prime::hmac_authenticator`, constructed from a token string the application supplies. It signs each frame with HMAC-SHA256, using a small SHA-256 and HMAC implementation written without dependencies; this is authentication, not encryption, and frames stay readable. Its settings:
- **Key derivation:** the key is derived from the token once, at construction, with a deliberately slow function (PBKDF2), so guessing the token from a captured frame is impractical even for moderately short tokens.
- **Code size:** 16 bytes (a truncated HMAC-SHA256), configurable.
- **Freshness window:** optional, off by default. When set, frames stamped older than the window are dropped, which limits replay of old captured frames; duplicate records are kept at least that long. Because offline-queued packages can be legitimately old, the window must suit the application.
- **Change-over:** a previous token can be accepted for a configurable time while a new one is rolled out.

The token is never sent, and never written to logs, history, exports, events or JSON renderings of frames.

**A3. Encryption belongs to the transport.** *(Must)*
Prime contains no encryption and no encryption hook. An application that wants frames hidden encrypts them in its transport, for example with TLS or by encrypting in `send` and decrypting before handing frames to Prime. The transport reports whether it is encrypted (T1), and Prime shows this in events and metrics.

**A4. Exposure is documented.** *(Must)*
Shared packages are sent whether or not any store will accept them, and authentication (A1) doesn't hide their contents, so anyone able to see the network can read them unless the transport encrypts them (A3). Without an authenticator and without a transport that checks senders, anyone on the network can inject packages. This is by design (P4, P9). The user guide states it plainly and explains when to use transport security, an authenticator, or both. Encryption doesn't hide message sizes or timing.

**A5. Per-package accept check.** *(May)*
An optional application callback, run after authentication and before a received package enters the store, that can drop it, for example by origin or topic. Dropped packages raise a local event only (P4).

**A6. End-to-end payload encryption.** *(May)*
Payloads can be encrypted by an application codec (S1) without any special support from Prime.

### 6.6 Flow control and resource limits (F)

**F1. Bounded queues.** *(Must)*
Every queue in the sharing module is bounded, with a configurable size: the outgoing and offline queues, incoming decode queues and polled-carrier queues. What happens when each is full is defined and reported locally.

**F2. Large payloads.** *(Should)*
A payload bigger than the transport's maximum frame size is split into chunks and put back together on arrival, or refused with a clear local error. Incomplete chunked packages are discarded after a configurable time.

**F3. Memory ceilings.** *(Should)*
History, duplicate-detection records, offline queues and reassembly buffers all have memory limits, and their use is reported in metrics (O2).

### 6.7 Transport (T)

Prime never sets up networking. The application writes the transport, and Prime only hands it frames and listens to what it reports.

**T1. Transport class.** *(Must)*
`prime_core` defines an abstract `prime::transport`, registered with `pn.transport_register` like the timestamper (L3). Prime calls it to send one whole frame (`send`, which must not block; the transport queues internally if it needs to), and asks for its maximum frame size and whether it is encrypted. The transport tells Prime what happened through protected calls: `opened()`, `closed()`, `received(frame)` and `error(code, text)`.

The application's transport owns everything about the network: connecting, addresses, reconnecting, encryption, authentication of connections, and topology (broadcast, relay or direct links). Prime never addresses a frame to a particular node.

**T2. Connection state comes from the transport.** *(Must)*
`opened()` starts discovery and synchronisation (D4, D6) and sends the offline queue (L9). `closed()` makes shared publishes queue. Prime never decides on its own that the network is up or down; heartbeats (D8) only judge whether peers are present.

**T3. Threading.** *(Must)*
`opened`, `closed`, `received` and `error` may be called from any thread. Prime queues what they report and handles it on its own thread, or on the application's thread when sharing is polled (I1). Prime calls `send` from one thread at a time.

**T4. Several transports.** *(Should)*
More than one transport can be registered, for example a local network and a remote relay. Which transports a carrier uses is configurable. A package received on one transport is never forwarded to another by Prime.

**T5. Loopback transport with fault injection.** *(Must)*
A ready-made `prime::transport` that connects several stores in one process, for tests, examples and running several nodes in one application. It can inject latency, reordering between senders, dropped frames, duplicates and disconnects.

**T6. Reference transport.** *(Should)*
A simple reference transport for desktop tools and examples, for example a small relay server that passes every frame to every connected node, over TCP with length-prefixed frames. It is written exactly as an application would write its own transport. It may use platform sockets, so it lives in its own optional target and the libraries stay standard C++ only.

**T7. Ordering expectations.** *(Must)*
The guide states that Prime expects frames from one sender to arrive whole and in order (L5). A transport that can't promise this must say so; Prime still never corrupts history, but per-origin order is then not guaranteed.

### 6.8 Integration, threading and API (I)

**I1. Threading model.** *(Must)*
With polled carriers (N5) and polled sharing (`pn.network_poll()`), everything can run on one application thread with no internal threads or timers. Otherwise, every internal thread is documented, along with which callbacks run on it.

**I2. No exceptions across the sharing API.** *(Must)*
Errors come back as result codes and local events, so a C wrapper stays simple. Existing APIs keep their current behaviour.

**I3. Plain-data public types.** *(Must)*
Ids are integers and strings, enums have stable values, and payloads can be `prime::value` (S2). A C wrapper is a thin layer.

**I4. Configuration.** *(Must)*
The sharing module has one configuration struct with documented defaults for queue sizes, limits, encoding, discovery and heartbeat timings, and timeouts. It holds no network addresses or secrets; those belong to the transport and the authenticator. It is checked at start, and an invalid configuration is reported, not used.

**I5. Clean shutdown.** *(Must)*
Stopping sharing either flushes or discards the outgoing queue, as chosen. No callback runs after the last transport is unregistered. Destroying the notification instance while transports are still registered is safe, and a transport that outlives its notification instance is never called back.

**I6. Versioning and compatibility.** *(Should)*
The libraries use semantic versioning. The frame format has its own version (S3). A receiver reads frames from senders one format version older than its own.

### 6.9 Observability (O)

**O1. Local events.** *(Must)* See L10.

**O2. Metrics.** *(Should)*
Cheap counters, read through an API, per carrier and per transport: packages and bytes sent and received, packages dropped by reason, late arrivals, queue depths and memory use. Metrics describe only this store (P4).

**O3. Diagnostic logging.** *(Should)*
A log hook (level, category, message) that the application routes wherever it likes. It never includes authenticator secrets (A2), and can render frames as JSON (S3). The existing CSV carrier log only writes when a topic has receivers, so it is not suitable for auditing shared traffic.

### 6.10 Build, platforms and performance (B)

**B1. Builds and platforms.** *(Must)*
`prime_core` and `prime_notification` build as static libraries (shared optional) through CMake, with presets or toolchain notes for each target:
- macOS (universal arm64 and x86_64)
- Linux (x86_64, arm64)
- Windows (MSVC x64)
- iOS (arm64 device and simulator, as an XCFramework or static libraries)
- Android (arm64-v8a, x86_64)
- WebAssembly through Emscripten (Should)

**B2. Optional module.** *(Must)*
Sharing is built into `prime_notification` by default and costs nothing until a transport is registered (P1). A CMake option (`PRIME_NETWORKING`, on by default) leaves it out entirely; `transport_register` then reports that sharing is unavailable. The reference TCP transport is a separate optional target.

**B3. Performance targets.** *(Must)*
Measured by an included benchmark: at least 10,000 small shared packages (256 bytes or less) a second between two stores over loopback on a current desktop, and less than 1 ms of added latency at p99 over loopback.

**B4. No regression for local use.** *(Must)*
The existing notification benchmarks may get no more than 2% slower with the core additions in place and sharing unused (P1).

### 6.11 Verification (V)

**V1. Tests.** *(Must)*
Catch2 tests, like the rest of Prime, covering:
- two and three stores sharing over loopback
- carriers local by default, and only shared carriers sending and accepting
- with no authenticator, every frame the transport delivers accepted
- the HMAC authenticator: frames with the right token accepted, a wrong token or altered contents dropped, the token never present in a frame, the freshness window, and a previous token accepted during a change-over
- connection state driven only by the transport's `opened` and `closed`, and transport calls from other threads
- duplicates dropped, and a node never accepting its own packages
- history in timestamp order, tie-breaking, late arrivals and `history_last` converging across stores when packages arrive in different orders
- topic removal shared and applied in timestamp order
- offline queue, suspend and resume
- decode limits and unknown encodings
- JSON and CBOR frames received by the same store, and lossless round trips through both
- authenticator secrets never appearing in logs, exports or events
- an export and import round trip
- start-up: first store, joining store, reconnecting store and restarted store
- carrier synchronisation from the oldest store, falling back to the next oldest when it doesn't share the carrier or drops, and removal markers synchronised
- a carrier registered as shared after discovery synchronising on its own
- a carrier's shared publishes held until it is synchronised, and packages received during synchronisation merged
- peer list, leave announcements, heartbeats and dropped peers

**V2. Fuzzing.** *(Should)*
The frame and payload decoders are fuzz-tested.

**V3. Sanitizers in CI.** *(Should)*
Thread, address and undefined-behaviour sanitizer builds run on the test suite.

**V4. Soak and fault tests.** *(Should)*
Long runs over the fault-injecting loopback (T5), with convergence of current values checked at the end.

**V5. Examples and guides.** *(Must)*
Examples: a two-store basic example, a start-up example with a late joiner, an offline and reconnect example and a throughput example. Guides: a user guide in the style of the notification guide, plus short guides for writing a transport and for writing a C or engine binding.

---

## 7. Out of scope

- Addressing application notifications to particular stores, acknowledgements and delivery reports (P4). The peer list (D7) is informative only.
- Discovery, NAT traversal, relays and join flows. These belong to the application or the transport.
- Setting up networking: connections, addresses, reconnection, encryption, key management and certificates. All of these belong to the application's transport (T1, A3). Prime's only security feature is the optional authenticator (A1, A2).
- Language bindings and engine integrations. Prime keeps them thin (I2, I3) but doesn't ship them.
- Domain rules such as ownership, roles and visibility. Applications express them with separate carriers, or with A5.
- Merging concurrent edits inside one value (CRDT or OT). Prime keeps every package in timestamp order, and anything beyond that is the application's.
- File and storage locations.

## 8. Decisions and open questions

### 8.1 Decisions

1. **Wire format.** The encoding is selectable (S10). JSON and CBOR ship in version 1, both written without dependencies, with CBOR as the default and JSON for logs and debugging. BSON was rejected because it is larger than JSON for small messages and rarely used outside MongoDB. Protobuf was rejected as a Prime format because it needs schemas and a third-party dependency; applications can still send protobuf payloads through their own codecs (S1). Encryption is separate from the format and belongs to the transport (A3, P9).
2. **Ordering.** There is no host and no sequence numbers. Packages from one origin on one carrier keep their order (L5), and every store keeps history in timestamp order (N6), so current values converge without coordination (P7). Concurrent packages on one topic are all stored, in timestamp order.
3. **`prime::value` lives in `prime_core`** (S2), so it can be used without sharing, and export and import work without sharing.
4. **Header metadata is strings only** (N2).
5. **What is shared.** A carrier filter chain and per-carrier token lists were considered and dropped. A carrier is shared when registered with the shared flag, off by default (L2).
6. **Senders don't know their receivers** (P4). There is no host, no membership and no replies. Protecting shared packages on the network is the application's or transport's responsibility (P9, A4).
7. **Timestamps come from a pluggable `prime::timestamper`** in `prime_core` (N12). The default uses today's system clock calls; applications can register their own.
8. **`forward` and `dispatch` keep returning `bool`**, which describes local delivery only (L2).
9. **Hybrid logical clock.** Prime applies it on top of the registered timestamper for shared carriers, on by default and switchable per carrier (L7).
10. **Late arrivals are delivered by default**, marked with a `late` header flag, inserted into history at their place in time, and never made `history_last`. A carrier option limits them to history only (L6).
11. **Topic removal follows timestamp order.** An update older than a removal stays hidden even if it arrives later (N10).
12. **Start-up protocol.** Discovery is per store; synchronisation is per carrier, with each shared carrier requesting its own current values by a datagram on `prime.link` (D3 to D6). P4 is narrowed accordingly: only this protocol knows which stores exist (D2).
13. **The oldest store is the source of truth** for each carrier it shares (D5, D6).
14. **A peer list is available through the API** (D7).
15. **Stores announce leaving and send heartbeats**, so peers that drop unexpectedly are detected (D8).
16. **No saved state for now.** A restarted store starts empty and synchronises (D10).
17. **The carrier alone decides what is shared** (L2). There is no per-publish share flag.
18. **Two-way synchronisation is Later** (D11).
19. **The application sets up networking, and services register alike.** Prime defines `prime::transport` in `prime_core`; the application's transport connects, encrypts and reports connection state. Registering a transport with the notification instance turns sharing on, exactly as a timestamper is registered (T1, L3). There is no separate link object, no network token in Prime's core API and no encryption hook.
20. **Authentication is an optional pluggable service** (A1), with no default. Prime ships an HMAC authenticator built from a token, using PBKDF2 key derivation, a 16-byte code and an optional freshness window that is off by default (A2).

### 8.2 Open questions

None at present.

---

## Appendix A. Findings in the current code that affect the design

- `pkg_header::type_` is a `std::type_index` from `typeid`, which depends on RTTI and can't be serialized (N8).
- `carrier::forward` delivers at once, while earlier `dispatch` packages may still be queued, so receivers can see packages out of publish order (N9).
- History is appended in delivery order. Keeping it in timestamp order (N6) changes `carrier::forward` and the dispatch thread, which both append to the end of the list today.
- `carrier::forward` holds the carrier mutex while calling receivers, so taps and sharing code must never `forward` on the same carrier (N3).
- Receiver exceptions are caught and dropped silently (N11).
- The CSV log only writes for topics that have receivers (O3).
- Timestamps are formatted wall-clock strings (N1, N12).
- A dispatched package is written to history when it is delivered, so `history_last` lags behind queued dispatches. That is acceptable, but it should be written down.
- Found while preparing the design, and fixed before new work (design section 2): `<format>`, a C++20 header, is included though Prime targets C++17; a dispatched package can be lost when the carrier lock is busy; a throwing receiver stops later receivers from being called; template `forward` and `dispatch` look up carriers without the lock; and a receiver that unbinds itself during delivery deadlocks.
