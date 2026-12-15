# Prime networking: phase 0 baseline

Recorded Dec 14, 2026, before any networking work, on branch `feature/networking`.

Environment: Ubuntu 22.04, GCC 11.4, 4 cores, CMake 4.5 with Ninja, Catch2 3.7.1.

## Build

The unmodified code did not build on GCC with C++17:

- `prime_notification.h` includes `<format>`, a C++20 header (E1).
- `prime_topic.h` uses `std::mutex` without including `<mutex>`, and `prime_carrier.h` uses `std::atomic`, `std::ofstream` and `std::string` without including their headers. Apple Clang includes these indirectly, GCC does not.

The baseline below was taken after adding only those includes and removing `<format>`, which changes no behaviour.

## Unit tests

| Target | Result |
| --- | --- |
| `prime_core_unit_tests` | 59 test cases, 164 assertions, all passed |
| `prime_notification_unit_tests` | 13 test cases, 196 assertions, all passed |

## Examples

| Example | Result |
| --- | --- |
| `prime_threadpool_basic` | exit 0 |
| `prime_threadpool_robust` | exit 0, "TEST PASSED" |
| `prime_threadpool_performance` | exit 0 |
| `prime_notification_basic` | exit 0 |
| `prime_notification_robust` | exit 0, 540,000 of 540,000 expected callbacks, "TEST PASSED" |
| `prime_notification_performance` | exit 0 |

## Performance baseline for B4 (Release, `prime_notification_performance`, 1,000,000 rounds)

| Slots | Mode | Total time | Per slot invocation |
| --- | --- | --- | --- |
| 1 | Forward (sync) | 2701.2 ms | 2 µs |
| 1 | Dispatch (async) | 4345.1 ms | 4 µs |
| 10 | Forward (sync) | 2741.3 ms | 274 ns |
| 10 | Dispatch (async) | 4330.4 ms | 433 ns |
| 50 | Forward (sync) | 3025.2 ms | 60 ns |
| 50 | Dispatch (async) | 4432.1 ms | 88 ns |
| 100 | Forward (sync) | 3371.4 ms | 33 ns |
| 100 | Dispatch (async) | 4537.7 ms | 45 ns |

Timings on a shared machine vary by a few percent between runs; B4 is checked by running baseline and new code back to back on the same machine.
