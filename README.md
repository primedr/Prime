# Prime

Prime is a lightweight performance-driven C++17 framework for concurrent, event-driven applications. It provides building-block libraries for thread management, asynchronous job execution, type-safe value containers, and publish-subscribe notification that can be shared between processes and machines — all designed to compose cleanly and work safely across shared library boundaries.

## Projects

### core (`prime_core`)

The core library. Provides the foundational types used throughout the framework.

**`prime::threadpool`** — A priority-ordered worker-thread pool. Supports five job priority levels, starvation prevention via aging, per-job deadlines, cancellation, completion callbacks, and optional auto-scaling. → [User Guide](core/docs/Prime_Threadpool_User_Guide.md)

**`prime::any`** — An RTTI-independent, type-erased value container. A drop-in for `std::any` that is stable across shared library boundaries because type identification uses a compile-time hash rather than `std::type_info`. → [User Guide](core/docs/Prime_Any_User_Guide.md)

**`prime::handle<Signature>`** — A move-only callable wrapper built via `prime::make_handle`. Adapts free functions, class methods, and lambdas to a uniform type, with optional owner tracking for automatic binding cleanup. → [User Guide](core/docs/Prime_Handle_User_Guide.md)

**`prime::queue<Type>`** — A thread-safe blocking FIFO queue with shutdown support, built on a mutex and condition variable for safe producer-consumer use. → [User Guide](core/docs/Prime_Queue_User_Guide.md)

**`prime::value`** — A self-describing tree value (null, boolean, integer, real, string, bytes, array, map) with lossless, deterministic CBOR and JSON encodings, decode limits for untrusted input, and a registry of codecs that turn application types into values and back. → [User Guide](core/docs/Prime_Value_User_Guide.md)

**Services** — Interfaces an application can supply to Prime: `prime::timestamper` (the clock that stamps packages) and `prime::authenticator` (signs and checks frames sent between stores), with `prime::hmac_authenticator` ready to use and the hashing it is built on (SHA-256, HMAC, PBKDF2).

### notification (`prime_notification`)

A thread-safe publish-subscribe notification framework built on `prime_core`. Organises messages into named channels (carriers) and string topics. Supports synchronous (`forward`) and asynchronous (`dispatch`) delivery, automatic receiver lifetime management via `prime::receiver`, history as a thread-safe per-topic data store, and optional CSV logging. → [User Guide](notification/docs/Prime_Notification_User_Guide.md)

**Networking** — Stores in different processes or on different machines can share chosen carriers. The application supplies the network as a transport (and optionally an authenticator); Prime handles framing, discovery, start-up synchronisation, ordering by timestamp, duplicates and events. Built by default; configure with `-DPRIME_NETWORKING=OFF` to leave it out. → [User Guide](notification/docs/Prime_Networking_User_Guide.md)

## Repository Layout

```
Prime/
├── CMakeLists.txt            # Root — adds core and notification subdirectories
├── CMakePresets.json         # Configure, build, and test presets
├── LICENSE.md
├── CHANGELOG.md
├── README.md
├── core/
│   ├── CMakeLists.txt
│   ├── libs/prime_core/src/  # Library headers and sources
│   ├── apps/
│   │   ├── basic/            # prime_threadpool_basic example
│   │   ├── robust/           # prime_threadpool_robust example
│   │   └── performance/      # prime_threadpool_performance example
│   ├── unit_tests/           # Catch2 unit tests
│   └── docs/                 # User guides for each component
└── notification/
    ├── CMakeLists.txt
    ├── libs/prime_notification/src/  # Library headers and sources
    ├── apps/
    │   ├── basic/            # prime_notification_basic example
    │   ├── robust/           # prime_notification_robust example
    │   ├── performance/      # prime_notification_performance example
    │   └── network_*/        # sharing between stores: basic, startup, reconnect, auth, performance
    ├── unit_tests/           # Catch2 unit tests
    └── docs/                 # User guides (notification, networking) and the networking design
```

## Supported Platforms

Prime targets any platform with a conforming C++17 toolchain. There are no platform-specific APIs, OS abstractions, or compiler intrinsics beyond what the C++17 standard library provides — concurrency via `std::thread`, `std::mutex`, and `std::atomic`; callables via `std::function`; and time via `std::chrono`. Type erasure is handled by `prime::any`, a purpose-built replacement for `std::any` that guarantees stable type identification across shared library boundaries. If the standard library implementation is complete and correct, Prime will build and run.

Tested platforms include macOS (Apple Clang), Linux (GCC, Clang), and Windows (MSVC). Any other platform supported by a C++17-conforming compiler — embedded targets, BSDs, and so on — should work without modification.

The minimum compiler versions required for full C++17 support are GCC 7, Clang 5, Apple Clang 10 (Xcode 10), and MSVC 19.14 (Visual Studio 2017 15.7). `prime_notification` uses `std::filesystem` (for `log_open`), which on Apple platforms needs a deployment target of macOS 10.15 or iOS 13 or later; on GCC 8 and earlier it also needs `-lstdc++fs`.

## Dependencies

| Dependency | Version | Required by |
|---|---|---|
| C++ compiler with C++17 support | — | Both projects |
| CMake | ≥ 3.20 | Both projects |
| [Catch2](https://github.com/catchorg/Catch2) | v3 | Unit tests (both projects) |

Catch2 must be installed and findable by CMake (`find_package(Catch2 3 REQUIRED)`). The recommended approach is to install it via your system package manager or vcpkg/Conan, or to build it from source and install it so CMake can locate it.

## Building

### Using CMake presets (recommended)

`CMakePresets.json` at the repo root defines four presets: `debug`, `release`, `ninja-debug`, and `ninja-release`.

```bash
cmake --preset debug
cmake --build --preset debug
```

```bash
cmake --preset release
cmake --build --preset release
```

Two more presets build with sanitizers (GCC or Clang; not MSVC): `asan` (AddressSanitizer and UndefinedBehaviorSanitizer) and `tsan` (ThreadSanitizer; use Clang or GCC 12 and later). Run them the same way, for example `cmake --preset asan`, `cmake --build --preset asan`, `ctest --preset asan`.

Each preset writes its build tree to `build/<preset-name>` so they can coexist. IDEs such as VS Code, CLion, and Xcode pick up the presets automatically.

### Manual configuration

If you prefer to specify options by hand:

```bash
mkdir build
cmake -S . -B build
cmake --build build
```

To choose a generator or build type explicitly:

```bash
mkdir build
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### Build targets

| Target | Description |
|---|---|
| `prime_core` | Static library |
| `prime_core_unit_tests` | Catch2 unit tests for core |
| `prime_notification` | Static library |
| `prime_notification_unit_tests` | Catch2 unit tests for notification |
| `prime_threadpool_*`, `prime_notification_*` | Example applications (`basic`, `robust`, `performance`, and with networking `network_basic`, `network_startup`, `network_reconnect`, `network_auth`, `network_performance`) |

| Option | Default | Effect |
|---|---|---|
| `PRIME_NETWORKING` | `ON` | Build sharing between stores into `prime_notification`, and the network examples |

### Running tests

With a preset:

```bash
ctest --preset debug
```

Or against a manual build directory:

```bash
ctest --test-dir build
```

CTest runs every unit test and every example application; each example must exit with status 0.

## License

All projects are governed under the MIT license. See the root [`LICENSE.md`](LICENSE.md), with copies also present in each project directory.
