# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

### Added

- **Networking:** stores in different processes or on different machines can share carriers registered with `carrier_options{true}`. The application supplies the network as a `prime::remote_transport` and optionally a `prime::authenticator`. Prime handles framing (CBOR or JSON), discovery, start-up synchronisation from the oldest store, heartbeats, ordering by timestamp, duplicates, an offline queue and events on the local carrier `prime.status`. Built by default; `PRIME_NETWORKING=OFF` leaves it out.
- `notification::transport_register` / `transport_unregister`; `prime::transport`, `local_transport` (the default) and `remote_transport`; `prime::loopback_transport` and `loopback_hub` for tests and examples.
- `notification::timestamper_register` / `timestamper_unregister` and `prime::timestamper`: the clock that stamps packages can be supplied by the application. Timestamps never go backwards within one instance.
- `notification::carrier_register(car, carrier_options)`.
- `notification::history_last(car)` and `carrier::history_last()`: the last history entry of every topic.
- Package headers carry `timestamp_us`, `origin`, `run`, `id`, `flags` (`pkg_flag::LATE`, `pkg_flag::SYNC_REPLY`) and the payload's `type`.
- `prime::value` with deterministic CBOR (RFC 8949) and lossless JSON encodings, `decode_limits`, and `codec_registry` for payload types.
- `prime::authenticator`, `prime::hmac_authenticator` (PBKDF2-HMAC-SHA256 key, HMAC-SHA256 frame codes) and `prime::crypto` (SHA-256, HMAC-SHA256, PBKDF2, constant-time comparison, secure wipe).
- `transport_settings::source`: marks a store as the session's source of truth; other stores synchronise from a source first, and ask a source found later for anything newer. `peer_info::source` reports it.
- `prime.status` event `node_conflict`: another store uses this store's node id.
- `decode_limits::max_total_items`: limits the number of values in a whole CBOR or JSON input.
- CMake presets `asan` (AddressSanitizer and UndefinedBehaviorSanitizer) and `tsan` (ThreadSanitizer).
- Examples `prime_notification_network_basic`, `_startup`, `_reconnect`, `_auth` and `_performance`; every example is run by CTest.
- User guides: networking, `prime::value`.

### Changed

- History is kept in timestamp order rather than arrival order. A package older than its topic's newest entry is inserted in its place, delivered with `pkg_flag::LATE`, and never becomes the current value.
- Every publish goes through the notification instance's transport; with the default local transport, delivery is unchanged.

### Fixed

- The notification library didn't build with GCC: it included C++20's `<format>` and relied on headers it didn't include (`<mutex>`, `<atomic>`, `<fstream>`, `<string>`, `<sstream>`).
- A dispatched package could be dropped when the carrier map was busy.
- A receiver that threw stopped the remaining receivers of that package from being called.
- Template `forward` returned `true` for a carrier that doesn't exist.
- A data race on the notification thread's shutdown flag.
- `threadpool::wait()` could return before the last job's `on_complete` had run.
- Data races in `threadpool`: the constructor filled the worker list without the pool lock, and workers read the shutdown flag outside it.
- `notification::unbind_all` could deadlock against a concurrent `bind`.
- A `connection` (and so a tracked receiver) destroyed after its notification instance read freed memory; it now checks a lifeline shared with the instance, and the two can be destroyed in either order, on any threads.
- The `robust` examples shared one random-number generator across threads.
- A store restarted with the same node id now gets back the values it published before restarting.
- Synchronisation replies refused by a busy transport are retried, and `sync_complete` is sent only after them.
- Synchronisation that failed because a store didn't answer in time is retried, with backoff, while other stores are known.
- Frames larger than the decode limit are refused before they are copied.
- The sharing engine's timers no longer depend on the store's timestamper, so a clock that jumps can't stall start-up.
- JSON refused subnormal reals (such as `1e-310`) with libc++.

### Known issues

- A class derived from `prime::receiver` can be called after its own members are destroyed, because `~receiver()` runs last. Call `unbind_all()` first in the derived destructor.
- A receiver that unbinds itself during delivery deadlocks, and a receiver that registers or unregisters carriers can deadlock against the notification thread.
