# Prime networking: verification

Phase 7 of `Prime_networking_implementation_plan.md` · Dec 16, 2026

## 1. Results

| Check | Build | Result |
| --- | --- | --- |
| Full CTest suite (149: unit tests and every example) | Linux, GCC 11, Release | All pass |
| Full CTest suite, except the three long examples | Linux, Clang 14 + libc++, Debug | All pass (145), twice in a row, after the E15 fix |
| Full CTest suite | macOS, Apple Clang + libc++, Debug (run by the owner) | All pass, after the fixes in E9–E11 |
| `PRIME_NETWORKING=OFF` | Linux, GCC 11 | Builds; 20 notification cases pass; network examples not built |
| Warnings (`-Wall -Wextra -Wpedantic`) | Linux, GCC 11 | None in the library, the network tests or the examples |
| AddressSanitizer + UndefinedBehaviorSanitizer (`asan` preset) | Linux, GCC 11, Debug | Every unit test and example clean, after the E12 fix. The two older performance examples take too long under the sanitizer; no reports before the time limit. |
| ThreadSanitizer (`tsan` preset) | Linux, Clang 14, RelWithDebInfo | Every unit test and example: no reports, after the fixes below. `prime_notification_robust` and `prime_notification_performance` ran 160 s under TSan without a report before the time limit. |
| B3 throughput and latency | Linux, GCC 11, Release | Met (section 3) |
| B4 no local regression | Linux, GCC 11, Release | Met (section 3) |

## 2. Found and fixed during verification

All but E15 predate the networking work; E15 was in the phase 4 engine.

| Finding | Found by | Fix |
| --- | --- | --- |
| E13: `threadpool`'s constructor added workers to its list without the pool lock while started workers read the list; workers also read `shutdown` outside the lock after a job. | ThreadSanitizer (Clang) | The constructor holds the pool lock while starting workers; the worker reads `shutdown` while it still holds the lock. |
| E14: `notification::bind` takes the carrier lock, then the receiver registry lock; `unbind_all` took them in the opposite order, so one thread binding while another unbinds all could deadlock. | ThreadSanitizer | `unbind_all` takes the owner's bindings out under the registry lock, then unbinds without it. |
| E12: a `connection` destroyed after its notification instance read freed memory (`prime_notification_robust` at exit). | AddressSanitizer | The instance and its connections share a lifeline (a shared mutex and an `alive` flag); connections never touch a destroyed instance, and the two can be destroyed in either order on any threads. New regression tests fail on the old code under AddressSanitizer. |
| E15: the sharing engine timed discovery, heartbeats and timeouts with the store's timestamper, so a timestamper that jumped back stalled start-up. Found when a test with a deliberately slow clock failed under load. | Test under load (Clang) | Timers use the steady clock. New regression test fails on the old engine. |
| `prime_notification.h` used `std::tuple` without `<tuple>` (as E10 with `<sstream>`). | Review | Included. |
| Both `robust` examples shared one `std::mt19937` across threads. | ThreadSanitizer | One generator per thread (`thread_local`). |
| Original notification tests: counters written on carrier threads were plain `int`; one receiver counted before writing the header the test then read; one test unregistered a carrier while holding the lock its receiver takes. | ThreadSanitizer | Atomic counters; write, then count; release the lock first. |

The earlier GCC 11 ThreadSanitizer reports on `condition_variable::wait_for` (design §8a) do not occur with Clang 14's ThreadSanitizer and the unchanged source, confirming they were false positives.

## 2a. Fixes from the integration evaluation (Dec 16)

An evaluation by a project integrating Prime reported ten items. All were confirmed against the code; the three most serious were reproduced with failing tests before being fixed.

| Item | Severity | Outcome |
| --- | --- | --- |
| 1. A store restarted with a stable node id never got back its own values (E16) | High | Fixed; regression test. A first fix by process run was not enough: a store restarted inside the same process shares the run, so the store now remembers the ids of packages it sent. |
| 2. Refused synchronisation replies skipped, `sync_complete` still sent (E17) | Medium | Fixed; regression test |
| 3. Lost synchronisation never retried while the same peers remain (E18) | Medium | Fixed; regression test |
| 4. Two stores sharing a node id ignore each other silently (E19) | Low | `node_conflict` event; regression test. The guide now says the node id must be a device id, unique per store. |
| 5. Unregistering discards queued publishes without an event | Low | Open |
| 6. Oversized frames copied before checks; no total-values limit (E20) | Low | Fixed; regression tests (network and core) |
| 7. Refused sends retried only every 100 ms | Low | Open (would need a "writable again" call on the transport) |
| 8. Catch2 required and tests always built | Build | Open (older than this work) |
| 9. `log_open` needs `std::filesystem` (macOS 10.15, iOS 13) | Check | README now states the deployment targets (older than this work) |
| 10. E5, E7, E8 | Known | Open |

Added at the same time: `transport_settings::source`, marking a store as the session's source of truth (design §7). After these changes: GCC Release 154 of 154; Clang 14 + libc++ 150 of 150 twice; AddressSanitizer + UBSan and ThreadSanitizer clean; network tests 4 of 4 under load; B3 unchanged (20,570 packages a second, p99 343 µs).

## 3. Performance

**B3** (`prime_notification_network_performance`, two runs):

| Measure | Target | Result |
| --- | --- | --- |
| Throughput, burst of 50,000 small packages over loopback | ≥ 10,000 a second | 20,650 and 21,320 a second |
| Latency at a steady pace, p99 | < 1 ms | 406 µs and 704 µs (p50 about 185 µs) |

**B4** (`prime_notification_performance`, no transport registered, against phase 0 `5e60cd6`, run alternately, two pairs, total time per row):

| Receivers | Mode | Phase 0 | Now | Change |
| --- | --- | --- | --- | --- |
| 1 | forward | 2,734 / 2,824 ms | 1,202 / 1,254 ms | 2.2× faster |
| 100 | forward | 3,427 / 3,544 ms | 1,834 / 1,873 ms | 1.9× faster |
| 1 | dispatch | 4,593 / 4,767 ms | 4,294 / 4,475 ms | 6% faster |
| 10 | dispatch | 4,562 / 4,640 ms | 4,196 / 4,292 ms | 8% faster |
| 50 | dispatch | 4,651 / 4,749 ms | 4,386 / 4,475 ms | 6% faster |
| 100 | dispatch | 4,729 / 4,851 ms | 4,762 / 4,943 ms | 0.7–1.9% slower, within run-to-run noise |

With a remote transport registered, `forward` on a local carrier is about 5% slower (design §5.2, open decision); B4 concerns no transport registered.

## 4. Platforms (B1)

| Platform | Status | Notes |
| --- | --- | --- |
| Linux | Verified: GCC 11 (libstdc++), Clang 14 (libc++ and libstdc++) | — |
| macOS | Verified by the owner: Apple Clang, libc++ | The JSON reader avoids libc++ stream parsing (E11). |
| Windows | Not built here | C++17 standard library only; no POSIX calls. The sanitizer presets don't apply to MSVC (`/fsanitize=address` exists, UBSan and TSan don't). Transports use the application's sockets (Winsock). |
| iOS | Not built here | Use the Xcode generator or an iOS toolchain file; libc++, so the macOS fixes apply. Close and reopen the transport when the app goes to the background. Expect `hmac_authenticator` key derivation to take about 0.3–0.6 s once. |
| Android | Not built here | The NDK uses Clang and libc++, as the Clang 14 + libc++ build verified here. Use the NDK's CMake toolchain file. Same background and key-derivation notes as iOS. |

## 5. Open items

| Item | Effect | Status |
| --- | --- | --- |
| E5, E7 | Deadlocks when a receiver unbinds itself or changes carriers during delivery. | Open (design §2). |
| E8 | Derived receivers must call `unbind_all()` first. | Open; documented. |
| Local-carrier cost with a transport registered | About 5%. | Open, for decision (design §5.2). |
| Bursts larger than `queue_size` | Oldest dropped, reported. | Documented; default unchanged. |

## 6. Requirements

Every requirement in `Prime_networking_requirements.md` has a test, or a reason it is checked another way.

| Requirement | Verified by |
| --- | --- |
| N1 Header identity | `Header identity fields`; `Sharing between stores` (identical header) |
| N2 RTTI-free type identity | `Header identity fields` (type token); `Frames round-trip packages` |
| N3 Carrier options | `Carrier options` |
| N4 History in timestamp order | `History in timestamp order`; `Ordering across stores` |
| N5 Late arrivals | `History in timestamp order`; `Ordering across stores`; `Example: reconnect` |
| N6 Timestamper | `Timestamper registration`; `system_timestamper follows the system clock` |
| N7 Defined local delivery order | `Local publishing keeps publish order` |
| N8 Removing a value | `Local publishing keeps publish order` (empty package becomes current); `Frames round-trip packages` (empty payload) |
| S1 `prime::value` | `value …` cases (7) |
| S2 CBOR and JSON | `CBOR …` (8) and `JSON …` (8) cases, including RFC 8949 Appendix A |
| S3 Payload codecs | `Built-in codecs round-trip` and the other codec cases |
| S4 Frame format | `Frames round-trip packages`; `Frames reject bad input` |
| S5 Decode limits and failures | `CBOR enforces decode limits`; `JSON enforces decode limits`; random-input cases; `Frames reject bad input` |
| T1, T1a, T1b Transports | `Transports carry every publish`; `Transport registration` |
| T2 Transport settings | `transport_settings defaults are valid`; `… rejects unusable values`; `null transport and invalid settings are refused` |
| T3 Authenticator on the transport | `Authentication between stores`; `Frames are authenticated` |
| T4 HMAC authenticator | `hmac_authenticator signs and verifies frames`; HMAC and PBKDF2 test vectors; `Example: authenticators` |
| T5 Registration and lifetime | `Transport registration` (destroying a store, reports after unregistering); `publishing while transports are swapped loses nothing locally` |
| T6 Connection state from the transport | `transport events are published on prime.status`; `Offline queue` |
| T7 Encryption belongs to the transport | Design and user guide (Prime encrypts nothing); `encrypted()` is reported in `transport_opened` |
| T8 Loopback transport | Used by every network test and example; `Network faults` |
| L1 Sending | `Sharing between stores` |
| L2 Receiving | `Sharing between stores` (duplicates, not shared, no codec, too large) |
| L3 Order | `Ordering across stores` |
| L4 Hybrid logical clock | `a reply from a store whose clock is behind still sorts after what it answers` |
| L5 Offline queue | `Offline queue`; `Example: reconnect` |
| L6 Events | Events checked throughout the network and start-up tests; listed in the user guide |
| L7 Bounded queues | `a full offline queue drops the oldest and says so`; throughput runs at `queue_size` |
| D1 `prime.link` | All start-up tests |
| D2 Discovery | `Discovery` |
| D3 Source of truth | `a joining store gets every topic's current value from the oldest peer` |
| D4 Carrier synchronisation | `Synchronisation` (10 sections) |
| D5 Peer list | `Peer list` |
| D6 Heartbeats and leaving | `Peer list` (leave, dropped after the timeout) |
| D7 Reconnecting and restarting | `Reconnecting and restarting` |
| D8 Documented limit | User guide, Start-up, Limits |
| I1 Threading | ThreadSanitizer runs; user guide, Taking Delivery on Your Own Thread |
| I2 No exceptions | New calls return `bool` and report events; decoders never throw (random-input cases); `Frames reject bad input` |
| I3 Versioning | Frame version and unknown keys (`Frames reject bad input`, `unknown envelope keys are ignored`); codec version passed to `decode` |
| B1 Platforms | Section 4 |
| B2 Optional sharing | `PRIME_NETWORKING=OFF` build; `Sharing is unavailable when built without it` |
| B3 Throughput | Section 3; `Example: performance` (lower bound) |
| B4 No local regression | Section 3 |
| V1 Unit tests | 38 notification and 100 core cases |
| V2 Sanitizers | `asan` and `tsan` presets; section 1 |
| V3 Examples and guides | Five network examples, all run by CTest; networking, value and notification guides |
