# Prime networking: implementation plan

Draft for review · Dec 14, 2026

This plan turns `Prime_networking_design.md` into ordered work on the `feature/networking` branch. Each phase builds, passes all tests (old and new) and is committed before the next starts. Design sections are given as §n; requirement ids in brackets.

---

## 1. Working method

- **Branch:** all work on `feature/networking`. Each phase is one or more commits with a message naming the phase, for example `phase 2: timestamp-ordered history`.
- **Done for every phase:** builds with `cmake --preset debug` and `release` on macOS and Linux; all Catch2 tests pass; no new compiler warnings at `-Wall -Wextra`; the existing `prime_notification_performance` result is recorded so B4 can be checked at the end.
- **Code style:** as in the existing sources: `///` doc comments on every declaration, parameter comments on definitions, `.h` declarations with `.hpp` inline templates, MIT header.
- **Tests:** Catch2 v3, same helpers as `prime_notification_test.cpp` (`wait_until`, test callbacks). Network tests use the loopback hub in deterministic mode and an injectable test timestamper, so they never sleep on real time.

## 2. Phases at a glance

| Phase | Work | Main files | Depends on |
| --- | --- | --- | --- |
| 0 | Fix existing issues E1–E7 | notification sources | — |
| 1 | Core services and values | `prime_core` new files | 0 |
| 2 | Notification core additions | header, carrier, notification | 1 |
| 3 | Frames and codecs | `prime_frame`, codec registry | 1, 2 |
| 4 | Network engine: send, receive, offline | `prime_network_engine`, loopback | 3 |
| 5 | Start-up protocol | engine, `prime.link` | 4 |
| 6 | Reference TCP transport | `prime_transport_tcp` | 4 |
| 7 | Examples | `notification/apps/network_*` | 5, 6 |
| 8 | Documentation | guides, README, CHANGELOG | 5, 6, 7 |
| 9 | Verification and hardening | CI, sanitizers, fuzz, benchmarks | all |

Rough size: about 6,000 lines of library code, 3,500 lines of tests, 1,200 lines of examples, plus guides.

---

## Phase 0. Fix existing issues (§2)

| Task | Change | Test added to `prime_notification_test.cpp` |
| --- | --- | --- |
| E1 | Remove `#include <format>` from `prime_notification.h`. | Build with `-std=c++17` in CI (phase 9). |
| E2 | In `notification::thread_entry`, take `carrier_mtx` with a blocking lock after `front()`, so no package is dropped. | `"dispatch is not lost while carriers are registered concurrently"`: one thread dispatches 10,000 packages while another registers and unregisters an unrelated carrier in a loop; all 10,000 arrive. |
| E3 | In `topic::notify`, catch per receiver and continue. | `"a throwing receiver does not stop later receivers"`. |
| E4 | Template `forward`/`dispatch` look up the carrier under `carrier_mtx`; `forward` returns `false` for a missing carrier. | `"forward to a missing carrier returns false"`. |
| E7 | `topic::notify` copies the receiver list under the lock and calls receivers outside it. | `"a receiver can unbind itself during delivery"`. |

E5 and E6 are done in phase 2, where they belong.

---

## Phase 1. Core services and values (`prime_core`)

### 1.1 Files

| File | Contents | Design |
| --- | --- | --- |
| `prime_services.h/.cpp` | `timestamper`, `system_timestamper`, `transport` (with `detail::transport_sink`, `detail::transport_access`), `authenticator` | §3.1–3.3 |
| `prime_crypto.h/.cpp` | `sha256`, `hmac_sha256`, `pbkdf2_hmac_sha256`, `constant_time_equal`, `secure_wipe` | §3.5 |
| `prime_hmac_authenticator.h/.cpp` | `hmac_options`, `hmac_authenticator` | §3.4 |
| `prime_value.h/.cpp` | `prime::value` | §4.1 |
| `prime_json.h/.cpp` | `json::encode/decode`, `limits` | §4.2 |
| `prime_cbor.h/.cpp` | `cbor::encode/decode` | §4.2 |
| `prime_codec.h/.hpp/.cpp` | `codec`, `codec_registry`, built-in codecs | §4.4 |

`core/CMakeLists.txt`: add the sources; rename the test executable to `prime_core_unit_tests` and add the new test files.

### 1.2 Code work

1. **Timestamper:** `system_timestamper::now_us` from `std::chrono::system_clock`; a `format_timestamp(uint64_t)` helper giving today's string format (with `localtime_r` / `localtime_s` instead of the mutex-guarded `localtime`).
2. **Transport base:** `sink_` with `sink_mutex_`; protected calls copy the `shared_ptr` and forward; `detail::transport_access::attach/detach` used by notification. Destructor detaches.
3. **Crypto:** SHA-256 per FIPS 180-4 (streaming `update`/`final`), HMAC per RFC 2104, PBKDF2 per RFC 8018 §5.2. `secure_wipe` with a `volatile` loop.
4. **HMAC authenticator:** derive the key in the constructor, wipe the token copy; `sign` truncates; `verify` uses `constant_time_equal`, tries the previous key until `previous_until_us`, checks freshness against the clock.
5. **Value:** `std::variant` storage; constructors for every integer width route to `int64_t`; equality; throwing and `get_*` accessors; `operator[]`.
6. **CBOR:** encoder with shortest heads and sorted map keys (sort by encoded key bytes); decoder with depth and size limits that rejects indefinite lengths and tags, and accepts non-shortest forms.
7. **JSON:** encoder per §4.2 rules (sorted keys, `#i:` big ints, `$b` base64 bytes, reals always with `.`/exponent); recursive-descent decoder with limits and UTF-8 validation.
8. **Codec registry:** singleton with a `std::shared_mutex`; template `add<T>` stores `prime::type_token` via `detail::token_for<T>()`; built-ins registered on first use of `instance()`.

### 1.3 Tests (new files in `core/unit_tests/`)

- `prime_crypto_test.cpp`
  - SHA-256: FIPS 180-4 / NIST vectors (`""`, `"abc"`, the 448-bit and 896-bit messages, one million `a`).
  - HMAC-SHA256: all RFC 4231 test cases 1–7, including truncated case 5.
  - PBKDF2-HMAC-SHA256: RFC 7914 §11 vectors (1 and 80,000 iterations).
  - `constant_time_equal` true/false cases.
- `prime_hmac_authenticator_test.cpp`
  - sign/verify round trip; wrong token rejected; one flipped bit in frame or code rejected.
  - code sizes 8, 16, 32.
  - freshness window: accepted inside, rejected outside, off by default (test timestamper).
  - previous token accepted until `previous_until_us`, then rejected.
- `prime_value_test.cpp`: construction of every kind, accessors, `get_*` on wrong kind returns empty, nested maps/arrays, equality, `operator[]`.
- `prime_cbor_test.cpp`
  - RFC 8949 Appendix A examples for every kind Prime supports (encode and decode).
  - deterministic: same map built in different insertion orders encodes identically.
  - limits: depth, string length, item count and total size each rejected; truncated input rejected; never throws.
- `prime_json_test.cpp`: round trip of every kind; `2^63-1` and `-2^63` exact; bytes via `$b`; `17.0` stays real; sorted keys; malformed input and limits rejected.
- `prime_codec_test.cpp`: built-ins round trip; custom type registration; duplicate type and duplicate wire name refused; lookup by token and by name; decode receives the version.
- `prime_timestamper_test.cpp`: `system_timestamper` increases; `format_timestamp` matches today's `notification::timestamp()` format.

---

## Phase 2. Notification core additions

### 2.1 Code work

| Task | Change | Design | Req |
| --- | --- | --- | --- |
| 2.1 | `pkg_header`: replace `type_` with `type_token type`; add `timestamp_us`, `origin`, `run`, `id`, `meta`, `flags`; update constructors and `package` template constructor. Keep `header_type_name()` helper. | §5.1 | N1, N2, N8, E5 |
| 2.2 | `notification`: hold `std::shared_ptr<timestamper>`; `timestamper_register/unregister`; every package stamped with `now_us()` and formatted string; process-wide `run` and atomic `id`. | §3.1, §5.1 | N12 |
| 2.3 | `carrier_options`; new `carrier_register` overload; carriers store options. | §5.2 | L2, N5 |
| 2.4 | Polled carriers: no thread when `polled`; `dispatch` queues; `pump(car, max)` delivers on caller's thread. | §5.2 | N5 |
| 2.5 | History by key `(timestamp_us, origin, run, id)`: sorted insert from back; `late` flag; `deliver_late` option; trim from front; `history_last` hides removals. | §5.4 | N6, L6, E6 |
| 2.6 | `history_since(car, top, us)` and `history_since(car, us)`. | §5.4 | N7 |
| 2.7 | `topic_remove(car, top)` and removal ordering. | §5.4 | N10 |
| 2.8 | `forward(const package&)`, `dispatch(const package&)`. | §5.3 | N4 |
| 2.9 | Carrier taps with prefix; included in `unbind_all` and tracked-receiver cleanup. | §5.5 | N3 |
| 2.10 | `error_reporting(bool)` publishing `receiver_error` on `prime.status`. | §5.7 | N11 |
| 2.11 | `history_export` / `history_import` (needs CBOR/JSON and codecs from phase 1; envelope builder shared with phase 3, so 2.11 may be finished at the end of phase 3). | §5.8 | N13 |
| 2.12 | Document the delivery-order rule in the header comments. | §5.6 | N9 |

### 2.2 Tests (new file `notification/unit_tests/prime_notification_ext_test.cpp`)

- Header: new fields filled; `type` equals `detail::token_for<T>()`; `meta` carried through forward, dispatch and history.
- Timestamper: registered test timestamper drives `timestamp_us` and the string; unregister restores the system clock.
- Ids: `(run, id)` unique across 100,000 packages on several threads.
- Polled carrier: nothing delivered until `pump`; `pump(max)` limit respected; receivers run on the pumping thread.
- Timestamp order: packages forwarded with explicit headers out of order end up sorted; ties broken by origin then id; `history_last` is the newest.
- Late arrivals: flagged `late`; delivered when `deliver_late` is true, not delivered when false; never become `history_last`.
- Trimming with `history_limit` removes oldest by timestamp.
- `history_since` per topic and carrier-wide (merged order).
- `topic_remove`: `history_last` empty; an older package arriving later stays hidden; a newer one revives the topic.
- Publish with header: origin, id and timestamp unchanged after forward and dispatch.
- Taps: all-topics and prefix taps; order matches topic receivers; `untap`, `unbind_all` and tracked receiver destruction remove taps.
- Error reporting: off by default; on publishes `receiver_error` with carrier, topic and message.
- Export/import: round trip in CBOR and JSON restores every field and order exactly.
- Regression: the whole existing `prime_notification_test.cpp` passes unchanged.

---

## Phase 3. Frames and codecs

### 3.1 Code work

| Task | Change | Design |
| --- | --- | --- |
| 3.1 | `frame_encoding` interface; CBOR (id 1) and JSON (id 2) implementations. | §4.3 |
| 3.2 | `envelope_from_package(const package&, value&)` and `package_from_envelope(const value&, package&)` using the codec registry; unsigned 64-bit fields as 8-byte bytes. | §8.2 |
| 3.3 | `frame_encode(envelope, encoding, authenticator*, out)` and `frame_decode(bytes, encodings, authenticator*, limits)` returning a result enum (`ok`, `bad_prefix`, `unknown_encoding`, `auth_failed`, `decode_failed`, `limit_exceeded`). | §8.1 |
| 3.4 | Chunking: split into `k` chunk frames when larger than a maximum; reassembly buffer with timeout and memory accounting. | §7.1, F2 |
| 3.5 | `encoding_register` on notification. | §4.3 |

### 3.2 Tests (`notification/unit_tests/prime_frame_test.cpp`)

- Envelope round trip for every built-in payload type and for `prime::value`, in CBOR and JSON.
- Empty payload; metadata; flags; 64-bit run and id at their maximum values.
- Unknown envelope keys ignored.
- Prefix errors: wrong magic, unsupported version, unknown encoding id.
- With HMAC authenticator: accepted; altered byte rejected; wrong token rejected; no authenticator on receiver but code present treated as trailing data and rejected as `decode_failed`.
- Limits: oversized frame, deep nesting, huge string each rejected without throwing.
- Chunking: payload 5× max frame size split and reassembled; chunks out of order; a missing chunk times out and is discarded; memory released.
- Unknown wire name: `package_from_envelope` reports `no_codec`.

---

## Phase 4. Network engine: sending, receiving, offline

### 4.1 Code work

| Task | Change | Design | Req |
| --- | --- | --- | --- |
| 4.1 | `prime_network.h`: `net_result`, `network_config`, `peer_info`, `network_metrics`, `pkg_flag`. | §6, §7.7 | I2–I4 |
| 4.2 | `transport_register/unregister`, `authenticator_register/unregister`, `network_configure`, `network_poll`, `network_suspend/resume` on `notification`; engine created on first transport, destroyed with the last. | §6, §7 | L3, I5 |
| 4.3 | Engine parts: queues, duplicate set, HLC state, transport states, timers driven by the timestamper. | §7.1 | F1, F3 |
| 4.4 | Threaded and polled modes. | §7.2 | I1, T3 |
| 4.5 | Outbound pipeline with internal taps on shared carriers. | §7.3 | L2, L5 |
| 4.6 | HLC stamping for local publishes on shared carriers. | §7.4 | L7 |
| 4.7 | Inbound pipeline steps 1–11 (except `prime.link`, which arrives in phase 5). | §7.5 | L4, S4, S5 |
| 4.8 | Offline queue with merge-per-topic and drop-oldest; flushed on `opened()`. | §7.1 | L9 |
| 4.9 | Ephemeral prefixes: shared, never stored, never synced. | §5.2 | L12 |
| 4.10 | `prime.status` carrier and all events of §7.6; `log` hook. | §7.6 | L10, O3 |
| 4.11 | Metrics. | §7.8 | O2 |
| 4.12 | Loopback hub with fault injection and deterministic mode. | §10.1 | T5 |
| 4.13 | `PRIME_NETWORKING` CMake option with stub engine. | §11 | B2 |

Until phase 5, every shared carrier counts as synchronised as soon as a transport opens, so phase 4 can be tested on its own.

### 4.2 Tests (`notification/unit_tests/prime_network_test.cpp`)

All with a loopback hub in deterministic mode and a test timestamper.

- No transport registered: shared carriers behave as local; nothing queued.
- Two stores: a package on a shared carrier arrives in the other store with the same carrier, topic, payload and header; local carriers never leave.
- Three stores: everyone receives; nobody receives their own package back.
- Duplicates injected by the hub are dropped and counted.
- Carrier not shared on the receiver: dropped with `dropped{not_shared}`.
- No codec on the sender: `send_failed{no_codec}`; unknown wire name on the receiver: `dropped{no_codec}`.
- Authenticator: same token on both sides accepted; different tokens dropped with `auth_failed`; one side without authenticator can't talk to one with it.
- Mixed encodings: store A sends CBOR, store B sends JSON; both received by C.
- HLC: receiver with a clock 10 s behind still stamps its reply after the received package.
- Convergence: two stores publish the same topic concurrently with interleaved delivery orders; both end with the same `history_last` and history order.
- Late arrival flagged and delivered (and suppressed with `deliver_late = false`).
- Offline: transport closed → publishes queued; reopened → sent in order; queue full drops oldest with an event; merge-per-topic keeps only the newest.
- Ephemeral topic delivered but not in history.
- Polled mode: nothing happens until `network_poll()`; works with polled carriers on one thread.
- Lifetime: unregistering the last transport stops sharing; a transport calling `received` after unregister is ignored; destroying the notification instance with a registered transport is safe.
- `network_configure` rejects invalid configuration without applying it.
- Events: every event in §7.6 that phase 4 can raise is observed via a binding on `prime.status`; none contains a token.
- Faults: drop rate 10% with no crash or corruption; reorder between senders still converges.

---

## Phase 5. Start-up protocol (`prime.link`)

### 5.1 Code work

| Task | Change | Design | Req |
| --- | --- | --- | --- |
| 5.1 | `prime.link` internal shared carrier, topics and payloads. | §9 | D1 |
| 5.2 | Discovery state machine, discovery window, `discover_reply` addressed by `to`. | §9.1 | D4 |
| 5.3 | Peer table, `peer_list()`, heartbeats, peer timeout, `leave`, events. | §9.1 | D7, D8 |
| 5.4 | Source of truth ordering. | §9.2 | D5 |
| 5.5 | Per-carrier sync client: candidates, timeouts, `sync_not_shared`, fallback; holding a carrier's publishes until synced. | §9.3 | D6 |
| 5.6 | Sync server: replies from history with `sync_reply` flag and `to`, removal markers, `sync_complete`. | §9.3 | D6, N10 |
| 5.7 | Carrier registered as shared after discovery syncs on its own. | §9.3 | D6 |
| 5.8 | Reconnect and resume repeat discovery and sync from the newest held timestamp. | §9.3, §9.4 | D9, L11 |

### 5.2 Tests (`notification/unit_tests/prime_network_startup_test.cpp`)

- First store: no replies; ready after the discovery window; no sync traffic.
- Joining store: receives current values of every topic from the oldest peer; events `sync_started`/`sync_finished`.
- Source of truth: three stores with different start times; the joiner syncs from the oldest.
- Oldest doesn't share the carrier: answers `sync_not_shared`; joiner falls back to the next oldest.
- Source of truth drops mid-sync: joiner moves to the next oldest after timeout.
- Removal markers synchronised: a topic removed before the joiner started is absent in the joiner.
- Publishes during sync: delivered locally at once, sent to the network only after `sync_finished`.
- Packages received during sync merged correctly by timestamp.
- Carrier registered as shared after start-up syncs by itself.
- Reconnect: after a disconnect, only packages newer than the newest held are re-sent.
- Restart: a store with the same node id restarts empty and syncs; peers see a new start time.
- Peer list: joins, leaves (`leave`) and drops (missed heartbeats) all reflected with events.
- Sync replies addressed to another store are ignored by third parties.
- Two isolated groups reconnect: documented one-way behaviour observed (D11).

---

## Phase 6. Reference TCP transport (optional target)

### 6.1 Code work

- `notification/libs/prime_transport_tcp/src/prime_tcp_transport.h/.cpp`: `tcp_relay_server` (accept loop, per-client reader thread, forwards each frame to every other client) and `tcp_client_transport : public prime::transport` (connect with retry, reader thread calling `received`, `opened`/`closed`, writer queue so `send` never blocks).
- 4-byte big-endian length prefix; maximum frame size from configuration.
- POSIX sockets and Winsock behind a small platform layer; `PRIME_TRANSPORT_TCP` CMake option.

### 6.2 Tests (`prime_tcp_transport_test.cpp`, built only with the option)

- Two clients through a relay on `127.0.0.1` exchange shared packages.
- Client reconnects after the relay restarts; offline queue flushed.
- Frame larger than the maximum is refused.

---

## Phase 7. Examples (`notification/apps/`)

Each is one `.cpp` like the existing examples, printing what happens step by step.

| Example | Shows |
| --- | --- |
| `network_basic/prime_network_basic.cpp` | Two stores in one process over the loopback hub: a shared and a local carrier, publishing, receiving, history in both stores. |
| `network_startup/prime_network_startup.cpp` | A late joiner discovering peers and synchronising current values; the peer list; `prime.status` events. |
| `network_reconnect/prime_network_reconnect.cpp` | Disconnect, offline queue, reconnect and catch-up; late arrivals. |
| `network_auth/prime_network_auth.cpp` | A minimal custom authenticator, then the built-in HMAC authenticator; an impostor store being rejected. |
| `network_performance/prime_network_performance.cpp` | Throughput and latency over loopback for B3; local benchmark comparison for B4. |
| `network_tcp/prime_network_tcp.cpp` | Two processes (`--relay`, `--client name`) sharing over the reference TCP transport (built with `PRIME_TRANSPORT_TCP`). |

---

## Phase 8. Documentation

### 8.1 New `notification/docs/Prime_Networking_User_Guide.md`

Outline:

1. **What sharing does**: stores, shared carriers, publishing without knowing listeners, timestamp order.
2. **Quick start**: two stores over loopback in about 20 lines.
3. **Shared carriers**: `carrier_options`, local by default, ephemeral topics, late arrivals and the `late` flag.
4. **Pluggable services**: the registration pattern for timestamper, transport, authenticator and encodings.
5. **Writing a transport**, with a complete basic example:

   ```cpp
   // A basic transport: a UDP broadcast on the local network (illustrative; error handling trimmed)
   class udp_broadcast_transport : public prime::transport
   {
   public:
       udp_broadcast_transport(uint16_t port) : port_(port) {}
       void start()                                   // the application opens the network itself
       {
           sock_ = open_udp_broadcast_socket(port_);  // app's own socket code
           reader_ = std::thread([this] { read_loop(); });
           opened();                                  // tell Prime the network is up
       }
       void stop()  { closed(); close_socket(sock_); reader_.join(); }

       bool   send(const uint8_t* d, size_t n) noexcept override { return send_broadcast(sock_, port_, d, n); }
       size_t max_frame_size() const noexcept override { return 60'000; }
       bool   encrypted() const noexcept override { return false; }
       bool   ordered() const noexcept override { return false; }   // UDP may reorder or lose frames

   private:
       void read_loop() { uint8_t buf[65536]; while (auto n = receive_from(sock_, buf, sizeof buf)) received(buf, n); }
       uint16_t port_; int sock_ = -1; std::thread reader_;
   };

   auto net = std::make_shared<udp_broadcast_transport>(47000);
   pn.transport_register(net);
   net->start();
   ```

   Then: threading rules, `opened`/`closed`, frame sizes, ordering, lifetime.
6. **Making a transport more secure**: why the example is open (anyone on the LAN can read and inject); moving to TCP or WebSocket with TLS; verifying the server certificate; mutual TLS so only known devices connect; private networks or VPNs; relays that require login; keeping secrets out of logs; what encryption does not hide (sizes, timing).
7. **Writing an authenticator**, with a complete basic example:

   ```cpp
   // A basic authenticator: a fixed shared tag (illustrative only, NOT secure)
   class shared_tag_authenticator : public prime::authenticator
   {
   public:
       explicit shared_tag_authenticator(std::array<uint8_t, 8> tag) : tag_(tag) {}
       size_t code_size() const noexcept override { return tag_.size(); }
       bool sign(const uint8_t*, size_t, uint8_t* code) noexcept override
       { std::copy(tag_.begin(), tag_.end(), code); return true; }
       bool verify(const uint8_t*, size_t, const uint8_t* code, uint64_t) noexcept override
       { return std::equal(tag_.begin(), tag_.end(), code); }
   private:
       std::array<uint8_t, 8> tag_;
   };
   ```

   Then: why this only stops accidental mixing of networks, because anyone who sees one frame can copy the tag.
8. **Making an authenticator more secure**: the built-in `hmac_authenticator` (a code that depends on each frame's contents, so it can't be copied to new frames); long random tokens and how to generate them; key derivation; code size; the freshness window and its trade-off with the offline queue; changing tokens with `previous_token`; constant-time comparison; per-node keys or signatures for proving which node sent a frame; combining an authenticator with an encrypted transport.
9. **Start-up**: discovery, source of truth, synchronisation, peer list, heartbeats, leaving, reconnecting; the one-way limit.
10. **Events and metrics**: `prime.status` topics and payloads.
11. **Configuration reference**: every `network_config` field and default.
12. **Threading**: threaded and polled modes; running everything on one thread.
13. **Troubleshooting**: common drop reasons and what they mean.

### 8.2 Other documentation

- `Prime_Notification_User_Guide.md`: carrier options, polled carriers and `pump`, timestamp-ordered history and `late`, `topic_remove`, `history_since`, taps, publishing with a header, new header fields, timestamper, delivery-order rule, error reporting, export/import; the corrected statement about throwing receivers.
- New `core/docs/Prime_Value_User_Guide.md`: `prime::value`, JSON, CBOR, limits, codecs and the registry.
- New `core/docs/Prime_Services_User_Guide.md`: the service pattern; timestamper (with an example syncing to a server offset), transport and authenticator interfaces (pointing to the networking guide), hashing functions.
- `README.md`: new components, CMake options, the networking guide.
- `CHANGELOG.md`: an Unreleased section listing additions, the E1–E7 fixes and the `pkg_header::type` change.

---

## Phase 9. Verification and hardening

| Task | Detail | Req |
| --- | --- | --- |
| 9.1 | CI presets for ASan+UBSan and TSan; full test suite under each. | V3 |
| 9.2 | libFuzzer targets (built with Clang, optional) for `cbor::decode`, `json::decode` and `frame_decode`. | V2 |
| 9.3 | Soak test: five stores over the fault-injecting hub for 10 minutes with random disconnects; convergence checked at the end. | V4 |
| 9.4 | Benchmarks: B3 targets from `prime_network_performance`; B4 comparison against the phase 0 baseline. | B3, B4 |
| 9.5 | Platform builds: macOS universal, Linux x86_64/arm64, Windows MSVC x64, iOS and Android toolchain presets, Emscripten (Should). | B1 |
| 9.6 | Final check: every requirement in the traceability table of the design has a test or a documented reason. | all |

---

## 3. Risks and how they are handled

| Risk | Handling |
| --- | --- |
| Changing `pkg_header::type_` breaks application code that read it | Provide `header_type_name()`; note in CHANGELOG; the field was undocumented. |
| Timestamp-ordered insertion slows local publishing | Insert from the back (O(1) for newest); measured in B4. |
| Hand-written crypto has a subtle bug | Only standard constructions; every published test vector; fuzzing; constant-time compare. |
| Network tests flaky because of timing | Deterministic loopback mode and test timestamper; no real sleeps. |
| Sync replies flood a busy network | Replies only from the source of truth and only newer than `since`; ephemeral topics excluded. |
| Engine lifetime races on shutdown | Sink pattern (§3.2); tests for every destruction order. |
| Existing behaviour changes from fixes E2–E4, E7 | Each fix has its own test; listed in CHANGELOG. |

## 4. Decisions needed before coding starts

None are blocking. Two small defaults to confirm during review:

1. PBKDF2 iteration count for the HMAC authenticator (proposed 200,000: about 0.1 s once at start-up on a phone).
2. Default discovery window (proposed 0.5 s) and heartbeat interval (1 s) and peer timeout (5 s).
