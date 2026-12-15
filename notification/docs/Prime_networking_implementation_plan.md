# Prime networking: implementation plan

Draft for review · Revision 2 · Dec 14, 2026

This plan orders the work for `Prime_networking_design.md` on the `feature/networking` branch. Design sections are given as §n, requirement ids in brackets.

---

## 1. Working method

- Each phase builds, passes every test (old and new), and is committed before the next starts.
- Builds with the existing `debug` and `release` presets on macOS and Linux, without new warnings at `-Wall -Wextra`.
- Code follows the existing style: `///` comments on declarations, parameter comments on definitions, `.h` with `.hpp` for inline templates, MIT header.
- Tests use Catch2 v3 and the helpers already in `prime_notification_test.cpp`. Sharing tests use the loopback hub in deterministic mode and a test timestamper, so they never wait on real time.
- The `prime_notification_performance` result is recorded at phase 0, so the no-regression check [B4] has a baseline.

| Phase | Work | Depends on |
| --- | --- | --- |
| 0 | Fix existing issues E1–E4, E7 | — |
| 1 | Core: services, hashing, HMAC authenticator, `prime::value`, CBOR, JSON, codecs | 0 |
| 2 | Notification: header, timestamper, carrier options, timestamp-ordered history | 1 |
| 3 | Sharing: frames, engine, send and receive, offline queue, events, loopback | 2 |
| 4 | Start-up: discovery, peers, heartbeats, synchronisation | 3 |
| 5 | Examples | 4 |
| 6 | Documentation | 4 |
| 7 | Verification | all |

---

## Phase 0. Fix existing issues (design §2)

| Fix | Change | New test in `prime_notification_test.cpp` |
| --- | --- | --- |
| E1 | Remove `#include <format>`. | Build with `-std=c++17` (phase 7 CI). |
| E2 | `thread_entry` takes `carrier_mtx` blocking after `front()`. | 10,000 dispatches while another thread registers and unregisters a carrier: all arrive. |
| E3 | `topic::notify` catches per receiver and continues. | A throwing receiver doesn't stop the next one. |
| E4 | Template `forward`/`dispatch` look up under the lock; `forward` returns `false` for a missing carrier. | `forward` to a missing carrier returns `false`. |
| E7 | `topic::notify` copies receivers under the lock, calls outside it. | A receiver unbinds itself during delivery without deadlock. |

E5 and E6 are part of phase 2.

## Phase 1. Core (`prime_core`)

| File | Contents | Design |
| --- | --- | --- |
| `prime_services.h/.cpp` | `timestamper`, `system_timestamper`, `transport` (with internal sink), `authenticator` | §3 |
| `prime_crypto.h/.cpp` | `sha256`, `hmac_sha256`, `pbkdf2_hmac_sha256`, constant-time compare, secure wipe | §3.3 |
| `prime_hmac_authenticator.h/.cpp` | `hmac_authenticator` | §3.3 |
| `prime_value.h/.cpp` | `prime::value` | §6.1 |
| `prime_cbor.h/.cpp`, `prime_json.h/.cpp` | encode/decode with `limits` | §6.1 |
| `prime_codec.h/.hpp/.cpp` | `codec_registry` and built-in codecs | §6.2 |

**Tests** (new files in `core/unit_tests/`, added to a `prime_core_unit_tests` target):
- Hashing: FIPS 180-4 SHA-256 vectors; RFC 4231 HMAC-SHA256 cases 1–7; RFC 7914 §11 PBKDF2-HMAC-SHA256 vectors.
- HMAC authenticator: sign and verify; wrong token, altered frame and altered code rejected; code sizes 8, 16 and 32.
- `prime::value`: every kind, accessors, non-throwing accessors on the wrong kind, nesting, equality.
- CBOR: RFC 8949 Appendix A examples for the supported kinds; the same map built in different orders encodes identically; each limit enforced; truncated input rejected; never throws.
- JSON: round trip of every kind; `INT64_MIN` and `INT64_MAX` exact; bytes; `17.0` stays a real; malformed input and limits rejected.
- Codecs: built-ins round trip; a custom type; duplicate type or wire name refused; lookup by token and by name.
- Timestamper: system timestamper advances; the formatted string matches today's `notification::timestamp()` format.

## Phase 2. Notification changes

| Task | Change | Design | Req |
| --- | --- | --- | --- |
| 2.1 | `pkg_header`: `type_token type` replaces `type_` (E5); add `timestamp_us`, `origin`, `run`, `id`, `meta`, `flags`. | §4.1 | N1, N2, N8 |
| 2.2 | Timestamper held by notification; `timestamper_register/unregister`; packages stamped from it. | §3.1 | N12 |
| 2.3 | `carrier_options` and the new `carrier_register` overload. | §4.2 | L2 |
| 2.4 | Timestamp-ordered history, `late` flag, `deliver_late`, trimming from the oldest end (E6). | §4.3 | N6, L6 |
| 2.5 | `topic_remove` and removal ordering. | §4.3 | N10 |
| 2.6 | `forward(const package&)`, `dispatch(const package&)`. | §4.4 | N4 |
| 2.7 | Delivery-order rule in header comments. | §4.4 | N9 |

**Tests** (new `notification/unit_tests/prime_notification_ext_test.cpp`):
- New header fields filled and carried through forward, dispatch and history; `type` matches `detail::token_for<T>()`.
- A registered test timestamper drives `timestamp_us` and the string; unregistering restores the system clock.
- `(run, id)` unique across 100,000 packages from several threads.
- Out-of-order packages end up in timestamp order; ties by origin then id; `history_last` is the newest.
- Late packages flagged; delivered with `deliver_late` true, not delivered when false; never `history_last`.
- `history_limit` trims the oldest by timestamp.
- `topic_remove` hides the topic; an older package arriving later stays hidden; a newer one brings it back.
- Publishing with a header keeps origin, id and timestamp.
- The existing `prime_notification_test.cpp` passes unchanged.

## Phase 3. Sharing

| Task | Change | Design | Req |
| --- | --- | --- | --- |
| 3.1 | Frame encode and decode: prefix, envelope from and to package, CBOR or JSON, authentication code. | §6.3 | S3, S10, A1 |
| 3.2 | Public types: `net_result`, `network_config`, `peer_info`. | §5.6 | I2–I4 |
| 3.3 | `transport_register/unregister`, `authenticator_register/unregister`, `network_configure`, `network_suspend/resume`; engine created and destroyed with the transport; sink attach and detach. | §5.1, §3.2 | L3, T1–T3, I5 |
| 3.4 | Engine thread, bounded queues, duplicate set, timers from the timestamper. | §5.1 | F1, I1 |
| 3.5 | Sending: internal hook on shared carriers, hybrid clock, encode, sign, `send`. | §5.2 | L2, L7 |
| 3.6 | Receiving: steps 1–8, `prime.link` stubbed until phase 4. | §5.3 | L4, L5, S4, S5 |
| 3.7 | Offline queue. | §5.4 | L9 |
| 3.8 | `prime.status` events. | §5.5 | L10 |
| 3.9 | `loopback_hub` with faults and deterministic mode. | §8 | T5 |
| 3.10 | `PRIME_NETWORKING` CMake option and stub engine. | §9 | B2 |

Until phase 4, every shared carrier counts as synchronised once the transport opens.

**Tests** (new `notification/unit_tests/prime_network_test.cpp`):
- Frames: round trip of every built-in payload and `prime::value` in CBOR and JSON; maximum run and id values; unknown keys ignored; bad magic, version and encoding rejected; limits enforced.
- No transport registered: shared carriers behave as local; nothing queued.
- Two and three stores: shared packages arrive with identical header and payload; local carriers never leave; nobody receives their own package.
- Duplicates from the hub dropped; carrier not shared on the receiver dropped with `not_shared`; unknown codec reported on both sides; oversized package reported as `too_large`.
- Authenticator: same token accepted; different token dropped with `auth_failed`; a store without an authenticator can't exchange with one that has it.
- Mixed encodings: one store sends CBOR and another JSON; a third receives both.
- Hybrid clock: a store whose clock is 10 s behind still stamps its reply after the package it answers.
- Convergence: two stores publish one topic concurrently with different delivery orders and end with the same history.
- Offline: publishes queue while closed and are sent in order on reopen; a full queue drops the oldest with an event.
- Lifetime: unregistering stops sharing; transport calls after unregister are ignored; destroying the notification instance with a transport registered is safe.
- `network_configure` rejects invalid settings without applying them.
- Faults: 10% dropped and reordered frames cause no crash or corruption.

## Phase 4. Start-up (`prime.link`)

| Task | Change | Design | Req |
| --- | --- | --- | --- |
| 4.1 | `prime.link` carrier, topics and payloads. | §7 | D1 |
| 4.2 | Discovery and the discovery window. | §7 | D4 |
| 4.3 | Peer table, `peer_list()`, heartbeats, timeouts, `leave`, events. | §7 | D7, D8 |
| 4.4 | Per-carrier sync client: oldest first, `sync_not_shared`, timeouts, fallback; publishes held until synced. | §7 | D5, D6 |
| 4.5 | Sync server: current values and removal markers newer than `since`, then `sync_complete`. | §7 | D6, N10 |
| 4.6 | A carrier registered as shared later syncs on its own; reconnect and resume repeat discovery and sync. | §7 | D6, D9, L11 |

**Tests** (new `notification/unit_tests/prime_network_startup_test.cpp`):
- First store: no replies, ready after the window, no sync traffic.
- Joining store gets every topic's current value from the oldest peer.
- Oldest peer doesn't share the carrier: joiner falls back to the next oldest. Oldest drops mid-sync: same.
- Removal markers synchronised.
- Publishes during sync: delivered locally at once, sent only after `sync_finished`; packages received during sync merged by timestamp.
- Carrier registered as shared after start-up syncs on its own.
- Reconnect: only packages newer than the newest held are sent.
- Restart with the same node id: starts empty, syncs, peers see a new start time.
- Peer list reflects joins, `leave` and dropped heartbeats, with events.
- Sync replies addressed to another store are ignored.

## Phase 5. Examples (`notification/apps/`)

Single `.cpp` files like the existing examples, printing each step.

| Example | Shows |
| --- | --- |
| `network_basic` | Two stores over the loopback hub: a shared and a local carrier, publish and receive, history in both. |
| `network_startup` | A late joiner discovering peers and synchronising; the peer list and `prime.status` events. |
| `network_reconnect` | Disconnect, offline queue, reconnect and catch-up; a late arrival. |
| `network_auth` | The basic authenticator from the guide, then `hmac_authenticator`; a store with the wrong token being rejected. |
| `network_performance` | Throughput and latency over loopback [B3]; local benchmark comparison [B4]. |

## Phase 6. Documentation

### 6.1 New `notification/docs/Prime_Networking_User_Guide.md`

1. **What sharing does:** stores, shared carriers, publishing without knowing listeners, timestamp order.
2. **Quick start:** the code from design §1.
3. **Shared carriers:** `carrier_options`, late arrivals and the `late` flag, `topic_remove`.
4. **The service pattern:** registering a timestamper, transport and authenticator the same way.
5. **Writing a transport,** with a complete basic example:

   ```cpp
   // A basic transport: UDP broadcast on the local network (illustrative; error handling trimmed)
   class udp_broadcast_transport : public prime::transport
   {
   public:
       explicit udp_broadcast_transport(uint16_t port) : port_(port) {}

       void start()                                      // the application opens the network itself
       {
           sock_ = open_udp_broadcast_socket(port_);     // the app's own socket code
           reader_ = std::thread([this] { read_loop(); });
           opened();                                     // tell Prime the network is up
       }
       void stop() { closed(); close_socket(sock_); reader_.join(); }

       bool   send(const uint8_t* d, size_t n) noexcept override { return send_broadcast(sock_, port_, d, n); }
       size_t max_frame_size() const noexcept override { return 60'000; }
       bool   encrypted() const noexcept override { return false; }
       bool   ordered() const noexcept override { return false; }   // UDP can lose or reorder frames

   private:
       void read_loop()
       {
           uint8_t buf[65536];
           while (auto n = receive_from(sock_, buf, sizeof buf))
               received(buf, n);                         // hand each frame to Prime
       }
       uint16_t port_; int sock_ = -1; std::thread reader_;
   };

   auto net = std::make_shared<udp_broadcast_transport>(47000);
   pn.transport_register(net);
   net->start();
   ```

   Then: which thread calls what, `opened` and `closed`, frame sizes, ordering, lifetime.
6. **Making a transport more secure:** why the example is open (anyone on the network can read and inject); TCP or WebSocket with TLS; checking the server's certificate; mutual TLS so only known devices connect; private networks and VPNs; relays that require a login; what encryption doesn't hide (sizes, timing).
7. **Writing an authenticator,** with a complete basic example:

   ```cpp
   // A basic authenticator: a fixed shared tag (illustrative only, NOT secure)
   class shared_tag_authenticator : public prime::authenticator
   {
   public:
       explicit shared_tag_authenticator(std::array<uint8_t, 8> tag) : tag_(tag) {}
       size_t code_size() const noexcept override { return tag_.size(); }
       bool sign(const uint8_t*, size_t, uint8_t* code) noexcept override
       { std::copy(tag_.begin(), tag_.end(), code); return true; }
       bool verify(const uint8_t*, size_t, const uint8_t* code) noexcept override
       { return std::equal(tag_.begin(), tag_.end(), code); }
   private:
       std::array<uint8_t, 8> tag_;
   };
   ```

   Then: why it only stops networks being mixed up by accident, since anyone who sees one frame can copy the tag.
8. **Making an authenticator more secure:** the built-in `hmac_authenticator` (a code that depends on each frame's contents, so it can't be copied onto new frames); long random tokens and how to generate them; key derivation and code size; comparing in constant time; per-device keys or signatures to prove which device sent a frame; combining an authenticator with an encrypted transport.
9. **Taking delivery on your own thread:** receivers run on Prime's threads; three patterns for applications whose UI or engine must only be touched on one thread:
   - read current values with `history_last` each frame;
   - a receiver that pushes packages into a `prime::queue`, drained by the main loop;
   - the framework's own "run on the main thread" call (Godot `call_deferred`, Qt queued connections, Apple `dispatch_async` to the main queue, Win32 `PostMessage`).
10. **Start-up:** discovery, the oldest store as source of truth, carrier synchronisation, peer list, heartbeats, leaving, reconnecting; the one-way limit.
11. **Events:** `prime.status` topics and payloads.
12. **Configuration:** every `network_config` field and default.
13. **Troubleshooting:** each drop reason and what to check.

### 6.2 Other documents

- `Prime_Notification_User_Guide.md`: carrier options, timestamp-ordered history and `late`, `topic_remove`, publishing with a header, new header fields, the timestamper, the delivery-order rule, and the corrected statement about throwing receivers.
- New `core/docs/Prime_Value_User_Guide.md`: `prime::value`, CBOR, JSON, limits, codecs.
- `README.md`: new components, the `PRIME_NETWORKING` option, links to the guides.
- `CHANGELOG.md`: an Unreleased section with the additions, the E1–E7 fixes and the `pkg_header::type` change.

## Phase 7. Verification

| Task | Detail | Req |
| --- | --- | --- |
| 7.1 | CI presets for address and undefined-behaviour sanitizers and for thread sanitizer; full suite under each. | V3 |
| 7.2 | Benchmarks: B3 targets from `network_performance`; B4 against the phase 0 baseline. | B3, B4 |
| 7.3 | Platform builds: macOS universal, Linux, Windows MSVC, iOS and Android toolchain notes. | B1 |
| 7.4 | Every requirement in the design's traceability table has a test or a documented reason. | all |

---

## 2. Risks

| Risk | Handling |
| --- | --- |
| Changing `pkg_header::type_` breaks code that read it | Undocumented field; noted in CHANGELOG. |
| Timestamp ordering slows local publishing | Insert from the back (no cost for the newest); measured for B4. |
| A mistake in the hand-written hashing | Standard constructions only, checked against every published test vector, constant-time compare. |
| Flaky network tests | Deterministic loopback and test timestamper; no real sleeps. |
| Shutdown races between transport and store | Sink pattern (design §3.2) with a test for each destruction order. |

## 3. Defaults to confirm

1. HMAC authenticator key derivation: 200,000 PBKDF2 iterations (about 0.1 s once, on a phone).
2. Discovery window 0.5 s, heartbeat 1 s, peer timeout 5 s.
