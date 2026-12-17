# Prime networking: implementation plan

Draft for review · Revision 6 · Dec 16, 2026

This plan orders the work for `Prime_networking_design.md` (revision 3) on the `feature/networking` branch. Design sections are given as §n, requirement ids in brackets.

---

## 1. Working method

- Each phase builds, runs **all** unit tests (old and new) and **all** examples (old and new) successfully, and is committed before the next starts.
- Builds with the existing `debug` and `release` presets on macOS and Linux, without new warnings at `-Wall -Wextra`.
- Code follows the existing style: `///` comments on declarations, parameter comments on definitions, `.h` with `.hpp` for inline templates, MIT header.
- Tests use Catch2 v3 and the existing helpers. Sharing tests use the loopback hub in deterministic mode and a test timestamper, so they never wait on real time.
- The `prime_notification_performance` result is recorded in phase 0 as the baseline for [B4].

| Phase | Work | Depends on |
| --- | --- | --- |
| 0 | Fix existing issues E1–E4 (E5 deferred) | — |
| 1 | Core: services, hashing, HMAC authenticator, `prime::value`, CBOR, JSON, codecs | 0 |
| 2 | Notification: header, timestamper, carrier options, timestamp-ordered history | 1 |
| 3 | Sharing: frames, engine, send and receive, offline queue, events, loopback | 2 |
| 4 | Start-up: discovery, peers, heartbeats, synchronisation | 3 |
| 5 | Examples | 4 |
| 6 | Documentation | 4 |
| 7 | Verification | all |

---

## Phase 0. Fix existing issues (design §2)

**Before any change:** build everything and run every existing unit test and example, recording the results as the starting point:
- unit tests: `prime_threadpool_test` (core) and `prime_notification_test` (notification);
- examples: `prime_threadpool_basic`, `prime_threadpool_robust`, `prime_threadpool_performance`, `prime_notification_basic`, `prime_notification_robust`, `prime_notification_performance`.

Any existing failure is reported before work continues, so it isn't mistaken for a regression later. The two performance examples' results become the baseline for [B4].

| Fix | Change | New test in `prime_notification_test.cpp` |
| --- | --- | --- |
| E1 | Remove `#include <format>`; add missing standard includes. | The library builds with GCC 11 at C++17. |
| E2 | `thread_entry` locks `carrier_mtx` blocking after `front()`. | 10,000 dispatches while another thread registers and unregisters a carrier: all arrive. |
| E3 | `topic::notify` catches per receiver and continues. | A throwing receiver doesn't stop the next one. |
| E4 | Template `forward` returns `false` for a missing or inactive carrier. | Template `forward` to a missing carrier returns `false`. |
| E5 | Deferred (see design §2). | — |

**After the fixes:** all existing unit tests, the new tests above and all six existing examples run again and must pass. The examples are also registered with CTest (each must exit with status 0), so `ctest` runs them along with the unit tests from here on.

## Phase 1. Core (`prime_core`)

| File | Contents | Design |
| --- | --- | --- |
| `prime_services.h/.cpp` | `timestamper`, `system_timestamper`, `authenticator`, `transport_settings`, `transport` (with internal sink) | §3 |
| `prime_crypto.h/.cpp` | SHA-256, HMAC-SHA256, PBKDF2-HMAC-SHA256, constant-time compare, secure wipe | §3.2 |
| `prime_hmac_authenticator.h/.cpp` | `hmac_authenticator` | §3.2 |
| `prime_value.h/.cpp` | `prime::value` | §6.1 |
| `prime_cbor.h/.cpp`, `prime_json.h/.cpp` | encode and decode with `decode_limits` | §6.1 |
| `prime_codec.h/.hpp/.cpp` | `codec_registry` and built-in codecs | §6.2 |

**Tests** (new files in `core/unit_tests/`, in a `prime_core_unit_tests` target):
- Hashing: FIPS 180-4 SHA-256 vectors; RFC 4231 HMAC-SHA256 cases 1–7; RFC 7914 §11 PBKDF2-HMAC-SHA256 vectors.
- `hmac_authenticator`: sign and verify; a wrong token, an altered frame and an altered code are rejected.
- `prime::value`: every kind, accessors, non-throwing accessors on the wrong kind, nesting, equality.
- CBOR: RFC 8949 Appendix A examples for the supported kinds; the same map built in different orders encodes identically; each limit enforced; truncated input rejected; never throws.
- JSON: round trip of every kind; `INT64_MIN` and `INT64_MAX` exact; bytes; `17.0` stays a real; malformed input and limits rejected.
- Codecs: built-ins round trip; a custom type; duplicates refused; lookup by token and by name.
- Transport settings: defaults; validation accepts sensible values and rejects `peer_timeout_us <= heartbeat_us`.
- Timestamper: the system timestamper advances; the formatted string matches today's format.

## Phase 2. Notification changes

| Task | Change | Design | Req |
| --- | --- | --- | --- |
| 2.1 | `pkg_header`: `type_token type` replaces `type_`; add `timestamp_us`, `origin`, `run`, `id`, `flags`. | §4.1 | N1, N2 |
| 2.2 | Timestamper held by notification; `timestamper_register/unregister`; packages stamped from it. | §3.1 | N6 |
| 2.3 | `carrier_register(car, carrier_options opt = {})`. | §1 | N3 |
| 2.4 | Timestamp-ordered history; `late` flag; trimming from the oldest end. | §4.2 | N4, N5 |
| 2.5 | Internal `forward`/`dispatch` of a whole package, keeping its header (private, used by sharing). | §5.3 | L2 |
| 2.6 | Delivery-order rule in header comments. | §4.3 | N7 |

**Tests** (new `notification/unit_tests/prime_notification_ext_test.cpp`):
- New header fields filled and carried through forward, dispatch and history; `type` matches `detail::token_for<T>()`.
- A registered test timestamper drives `timestamp_us` and the string; unregistering restores the system clock.
- `(run, id)` unique across 100,000 packages from several threads.
- Packages inserted out of order end up in timestamp order; ties by origin, run, id; `history_last` is the newest.
- Late packages are flagged and delivered, and never become `history_last`.
- `history_limit` trims the oldest by timestamp.
- An empty package published after a value becomes the current value (the "gone" convention).
- Delivery-order rule as written.
- The existing `prime_notification_test.cpp` passes unchanged.

## Phase 3. Sharing

| Task | Change | Design | Req |
| --- | --- | --- | --- |
| 3.1 | Frame encode and decode: prefix, envelope, CBOR or JSON, authentication code. | §6.3 | S4, T3 |
| 3.2 | `delivery_target`, `transport`, `local_transport` (default) and `remote_transport`; `transport_register/unregister` swap the current transport safely; the remote transport's engine is created by `attach` and stopped by `detach`. | §3.3, §3.4, §5.1 | T1, T1a, T1b, T2, T5 |
| 3.3 | Engine thread, bounded queues, duplicate memory, timers from the timestamper. | §5.1 | L7, I1 |
| 3.4 | Sending: internal hook on shared carriers, hybrid clock, encode, sign, `send`. | §5.2 | L1, L4 |
| 3.5 | Receiving: steps 1–8 (`prime.link` stubbed until phase 4). | §5.3 | L2, L3, S5 |
| 3.6 | Offline queue; `opened()` and `closed()` handling. | §5.4 | L5, T6 |
| 3.7 | `prime.status` events. | §5.5 | L6 |
| 3.8 | `loopback_hub` with faults and deterministic mode. | §8 | T8 |
| 3.9 | `PRIME_NETWORKING` CMake option. | §9 | B2 |

Phase 3 was first built with the engine owned by `notification` and a sharing hook in each carrier, then restructured (Dec 15) so all delivery goes through a transport: `notification` reaches carriers only through `delivery_target`, and the engine lives inside `remote_transport`. The tests below apply to the restructured code.

Until phase 4, every shared carrier counts as synchronised once the transport opens.

**Tests** (new `notification/unit_tests/prime_network_test.cpp`):
- Frames: round trip of every built-in payload and `prime::value` in CBOR and JSON; maximum run and id values; unknown keys ignored; bad prefix rejected; limits enforced.
- No transport registered: shared carriers behave as local; nothing queued.
- Two and three stores: shared packages arrive with identical header and payload; local carriers never leave; nobody receives their own package.
- Duplicates dropped; a carrier not shared on the receiver dropped; unknown codec reported on both sides; an oversized package reported as `too_large`.
- Authenticator on the transport: same token accepted; different token dropped as `auth_failed`; a transport without an authenticator can't exchange with one that has it.
- CBOR from one store and JSON from another both received by a third.
- Hybrid clock: a store whose clock is 10 s behind still stamps its reply after the package it answers.
- Convergence: two stores publish one topic concurrently with different delivery orders and end with the same history.
- Offline: publishes queue while closed and are sent in order on reopen; a full queue drops the oldest with an event.
- Lifetime: unregistering stops sharing; transport calls afterwards are ignored; destroying the store with a transport registered is safe; registering invalid settings or a second transport returns `false`.
- Faults: 10% dropped and reordered frames cause no crash or corruption.

## Phase 4. Start-up (`prime.link`)

| Task | Change | Design | Req |
| --- | --- | --- | --- |
| 4.1 | `prime.link` carrier, topics and payloads. | §7 | D1 |
| 4.2 | Initial discovery window, then continuous discovery; a peer found later re-triggers synchronisation for carriers that found no one. | §7 | D2 |
| 4.3 | Peer table, `remote_transport::peers()`, heartbeats, timeouts, `leave`, events. | §7 | D5, D6 |
| 4.4 | Per-carrier synchronisation: oldest first, `sync_unavailable`, timeouts, fallback; publishes queued until synchronised. | §7 | D3, D4 |
| 4.5 | Serving synchronisation requests. | §7 | D4 |
| 4.6 | Carriers shared later synchronise on their own; reopening repeats discovery and synchronisation. | §7 | D4, D7 |

**Status (Dec 15):** implemented, not yet committed.
- `delivery_target` gained `shared_carriers()` and `history_last(car)`; peers are served from history (each topic's last entry), and a carrier without history has nothing to offer (design §7). `history_last(car)` is also public on `notification` and `carrier`.
- Synchronisation requests carry the newest timestamp held per topic instead of one `since` value (design §7, "Why per topic"); requirement D4 reworded to match.
- Receiving now checks addressing and "not shared" before duplicates (design §5.3), fixing a sync reply being dropped as a duplicate of a package refused earlier.
- Test helpers moved to `notification/unit_tests/prime_network_test_helpers.h` (probe transport that separates data frames from `prime.link` messages, fast start-up timings, stores that report when synchronised).
- Found E8 (design §2): receivers derived from `receiver` can be called after their members are destroyed. Test receivers unbind first; the library question is open.

**Tests** (new `notification/unit_tests/prime_network_startup_test.cpp`):
- First store: no replies; ready after the window.
- A peer whose reply arrives after the window is still added, and carriers that found no one then synchronise from it.
- A store that starts later is discovered by stores already running, at any time.
- A joining store gets every topic's current value from the oldest peer.
- The oldest peer doesn't share the carrier, or drops mid-sync: the joiner uses the next oldest.
- Publishes during synchronisation are delivered locally at once and sent only afterwards; packages received meanwhile merge by timestamp.
- A carrier registered as shared after start-up synchronises on its own.
- Reopening the transport: only values newer than those held are sent.
- Restart with the same node id: starts empty, synchronises, peers see a new start time.
- `remote_transport::peers()` reflects joins, leaves and dropped heartbeats, with events.
- Sync replies addressed to another store are ignored.

## Phase 5. Examples (`notification/apps/`)

Single `.cpp` files like the existing examples, printing each step.

| Example | Shows |
| --- | --- |
| `network_basic` | Two stores over loopback: a shared and a local carrier, publish and receive, history in both. |
| `network_startup` | A late joiner discovering peers and synchronising; `remote_transport::peers()` and `prime.status` events. |
| `network_reconnect` | Closing and reopening the transport; the offline queue; catch-up; a late arrival. |
| `network_auth` | The guide's basic authenticator, then `hmac_authenticator`; a store with the wrong token rejected. |
| `network_performance` | Throughput and latency over loopback [B3]; local benchmark comparison [B4]. |

**Unit tests** (new `notification/unit_tests/prime_network_examples_test.cpp`): each example's scenario is repeated as a Catch2 test that checks the outcome instead of printing it:
- basic: the shared carrier's value appears in the second store with an identical header; the local carrier's value doesn't.
- startup: the late joiner lists both peers and holds every current value once `sync_finished` is raised.
- reconnect: packages published while closed arrive in order after reopening; the late arrival is flagged and not current.
- auth: stores with the basic authenticator and the same tag exchange packages; with `hmac_authenticator`, a store with the wrong token is rejected with `auth_failed` and none of its packages are accepted.
- performance: a short run reaches a lower bound well under the B3 target, so the test stays reliable on slow CI machines; the full target is checked in phase 7.

Each new example is also registered with CTest. The phase ends with every unit test and every example, old and new, passing.

**Status (Dec 16):** implemented, not yet committed.
- Five examples in `notification/apps/network_*`, built and registered with CTest only when `PRIME_NETWORKING` is on. Each prints its steps, ends with `>>> TEST PASSED` or `>>> TEST FAILED`, and returns 1 on failure (the performance example fails only if packages are lost; the B3 targets are reported).
- Each example's store class unbinds first in its own destructor (E8), and uses a 300 ms discovery window instead of the 2 s default.
- `notification/unit_tests/prime_network_examples_test.cpp`: the five scenarios, checked.
- Measured with the performance example (Release, desktop VM): about 21,600 packages a second (target 10,000) and p99 latency 367 µs (target under 1 ms).
- Found and fixed: `remote_transport` copied every package, local carriers included; now only shared packages are copied. The remaining local-carrier cost with a transport registered is in design §5.2 (open, for decision).

## Phase 6. Documentation

### 6.1 New `notification/docs/Prime_Networking_User_Guide.md`

1. **What sharing does:** stores, shared carriers, publishing without knowing listeners, timestamp order.
2. **Quick start:** the code from design §1.
3. **Shared carriers:** `carrier_options`, late arrivals and the `late` flag, empty packages meaning "gone".
4. **Writing a transport,** with a complete basic example:

   ```cpp
   // A basic transport: UDP broadcast on the local network (illustrative; error handling trimmed)
   class udp_broadcast_transport : public prime::remote_transport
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

   protected:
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
   net->settings().node_id = "kitchen-tablet";          // optional settings
   pn.transport_register(net);   // replaces the default local transport
   net->start();
   ```

   Then: which thread calls what, `opened` and `closed` (including closing and reopening when the app goes to the background), frame sizes, ordering, lifetime, and every field of `transport_settings`.
5. **Making a transport more secure:** why the example is open (anyone on the network can read and inject); TCP or WebSocket with TLS; checking the server's certificate; mutual TLS so only known devices connect; private networks and VPNs; relays that require a login; what encryption doesn't hide (sizes, timing).
6. **Writing an authenticator,** with a complete basic example:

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

   net->authenticator(std::make_shared<shared_tag_authenticator>(my_tag));
   ```

   Then: why it only stops networks being mixed up by accident, since anyone who sees one frame can copy the tag.
7. **Making an authenticator more secure:** `hmac_authenticator` (a code that depends on each frame's contents, so it can't be copied onto new frames); long random tokens and how to generate them; why key derivation and constant-time comparison matter; per-device keys or signatures to prove which device sent a frame; combining an authenticator with an encrypted transport.
8. **Taking delivery on your own thread:** receivers run on Prime's threads. Three patterns for applications whose UI or engine must only be touched on one thread:
   - read current values with `history_last` each frame;
   - a receiver that pushes packages into a `prime::queue`, drained by the main loop;
   - the framework's own "run on the main thread" call (Godot `call_deferred`, Qt queued connections, Apple `dispatch_async` to the main queue, Win32 `PostMessage`).
9. **Start-up:** discovery, the oldest store as source of truth, carrier synchronisation (per topic), `remote_transport::peers()`, heartbeats, leaving, reconnecting; publishes held until a carrier is synchronised; the one-way limit and the request-size limit for carriers with very many topics.
10. **Events:** `prime.status` topics and payloads.
11. **Troubleshooting:** each drop reason and what to check.

### 6.2 Other documents

- `Prime_Notification_User_Guide.md`: `carrier_options`, timestamp-ordered history and `late`, new header fields, the timestamper, the delivery-order rule, the corrected statement about throwing receivers, and the rule from E8: a class derived from `receiver` calls `unbind_all()` first in its own destructor.
- New `core/docs/Prime_Value_User_Guide.md`: `prime::value`, CBOR, JSON, limits, codecs.
- `README.md`: new components, the `PRIME_NETWORKING` option, links to the guides.
- `CHANGELOG.md`: an Unreleased section with the additions, the E1–E4 fixes and the `pkg_header::type` change.

**Status (Dec 16):** written, not yet committed.
- New `notification/docs/Prime_Networking_User_Guide.md` (sections 1–11 above, plus payload types, timestamps and clocks, performance, receiver lifetime, building without networking, examples). The basic transport and authenticator are the examples above; the own-thread patterns name general frameworks only.
- New `core/docs/Prime_Value_User_Guide.md`.
- `Prime_Notification_User_Guide.md`: carrier options, header identity fields, timestamp-ordered history and `late`, `history_last(car)`, the delivery-order rule, the E8 rule, the timestamper, links to the networking guide.
- `README.md` and `CHANGELOG.md` (Unreleased: added, changed, fixed, known issues).
- Every code snippet in the guides that doesn't stand for application code was compiled and run against the library.

## Phase 7. Verification

| Task | Detail | Req |
| --- | --- | --- |
| 7.1 | CI presets for address and undefined-behaviour sanitizers and for thread sanitizer; full suite under each. | V2 |
| 7.2 | B3 from `network_performance`; B4 against the phase 0 baseline. | B3, B4 |
| 7.3 | Platform builds: macOS, Linux, Windows, iOS and Android toolchain notes. | B1 |
| 7.4 | Every requirement in the design's traceability table has a test or a documented reason. | all |

**Status (Dec 16):** done, not yet committed. Results, fixes, platform notes and the requirement-by-requirement check are in `Prime_networking_verification.md`. ASan/UBSan and TSan presets added; B3 and B4 met; E12, E13, E14 and E15 fixed. Integration evaluation (Dec 16): E16–E20 fixed and `transport_settings::source` added; see `Prime_networking_verification.md` §2a.

---

## 2. Risks

| Risk | Handling |
| --- | --- |
| Changing `pkg_header::type_` breaks code that read it | Undocumented field; noted in CHANGELOG. |
| Timestamp ordering slows local publishing | Insert from the back; measured for B4. |
| A mistake in the hand-written hashing | Standard constructions only, every published test vector, constant-time compare. |
| Flaky network tests | Deterministic loopback and test timestamper; no real sleeps. |
| Shutdown races between transport and store | Sink pattern (design §3.3) with a test for each destruction order. |

## 3. Agreed defaults

1. `hmac_authenticator` key derivation: 200,000 PBKDF2 iterations, fixed (measured at about 0.3 s once on a desktop; expect roughly 0.3–0.6 s on a phone).
2. Initial discovery window 2 s, then continuous discovery; heartbeat 1 s; peer timeout 5 s. All are transport settings.
