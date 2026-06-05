# Prime Any User Guide

## Introduction

`prime::any` is a lightweight, RTTI-independent, type-erased value container in C++ designed as a drop-in replacement for `std::any`. It stores a single value of any copyable or movable type and retrieves it via `prime::any_cast<T>()`. The key distinction from `std::any` is that type identification uses a compile-time hash of the type name rather than `std::type_info`, making it stable and correct across shared library boundaries within the same build.

This guide covers the design, usage, and examples. It assumes familiarity with C++17 features like templates, move semantics, and `std::shared_ptr`.

**Key include:**

```cpp
#include "prime_any.h"  // The only include required
using namespace prime;
```

---

## Design Overview

`prime::any` is a type-erased container that stores any copyable or movable C++ value alongside a compile-time type token derived by hashing the compiler-generated function signature string for the stored type. This token serves the same role as `std::type_index` but is identical across shared library boundaries because it depends only on the type's name as the compiler encodes it — not on a runtime-allocated `type_info` object whose address may differ between compilation units or shared objects.

The value is always heap-allocated via `std::shared_ptr<void>`, which makes ownership transfer safe across module boundaries even when those modules link against separate copies of the C++ runtime.

**Key design principles:**

- **RTTI-independence** — Type identification uses `prime::type_token` (a `uint64_t` FNV-1a hash) rather than `std::type_info`. No RTTI required.
- **Cross-boundary safety** — Heap allocation via `std::shared_ptr<void>` and compile-time-stable tokens make `prime::any` safe to pass across shared library boundaries.
- **Familiar interface** — The API mirrors `std::any` closely: `has_value()`, `reset()`, `type()`, and `any_cast<T>()` behave as expected.
- **Value semantics** — Copy and move behave correctly; copying an `any` shares ownership of the stored value via `shared_ptr` reference counting.

---

## Core Concepts

- **Type token** — A `uint64_t` compile-time constant derived by hashing the compiler's `__PRETTY_FUNCTION__` (or `__FUNCSIG__` on MSVC) for the stored type. Identical in every translation unit and shared library compiled from the same source in the same build. Not stable across different builds or compiler versions.
- **Type erasure** — The stored value is held as `std::shared_ptr<void>`. The concrete type is reintroduced only at the point of `any_cast`, which verifies the type token before performing an unchecked `reinterpret_cast`.
- **Empty state** — A default-constructed or `reset()` `any` holds no value. `has_value()` returns false and `type()` returns 0. Casting an empty `any` throws `prime::bad_any_cast`.
- **`prime::bad_any_cast`** — The exception thrown on type mismatch or cast of an empty `any`. Inherits from `std::bad_cast`. Using a `prime`-namespaced exception rather than `std::bad_any_cast` ensures catch clauses work correctly across shared library boundaries.

---

## Key Components

### prime::any (`prime_any.h`)

The type-erased container. Stores any copyable or movable value and retrieves it via `any_cast`.

### prime::type_token (`prime_any.h`)

A `uint64_t` alias. The compile-time type identifier used internally by `prime::any` and exposed via the `type()` method for use cases requiring type-safe dispatch without casting.

### prime::bad_any_cast (`prime_any.h`)

Exception thrown by the reference-returning `any_cast` overloads on type mismatch. Inherits from `std::bad_cast`.

### prime::detail::token_for<T>() (`prime_any.h`)

Internal constexpr function. Returns the `type_token` for `T`. Accessible directly if needed for type-safe dispatch patterns without constructing a full `any`.

---

## Storing Values

### Default construction — empty any

```cpp
prime::any a;
assert(!a.has_value());
```

### Construction from a value

```cpp
prime::any a = 42;
prime::any b = std::string("hello");
prime::any c = std::vector<double>{1.0, 2.0, 3.0};
```

Any copyable or movable type is supported. The value is copied or moved into heap-allocated storage.

### Move construction — avoids an extra copy for large types

```cpp
std::vector<int> large(100000);
prime::any a = std::move(large);   // large is moved into the any — no copy
```

### Assignment

```cpp
prime::any a;
a = 3.14f;      // assign a float
a = 100;        // replace with an int — previous value is released
```

### Copy and move

```cpp
prime::any a = 42;
prime::any b = a;           // b shares the stored value with a (shared_ptr ref count)
prime::any c = std::move(a); // c takes ownership; a becomes empty
```

---

## Retrieving Values

### Reference cast — throws on mismatch

```cpp
prime::any a = 42;

int& n = prime::any_cast<int>(a);          // mutable reference
const int& m = prime::any_cast<int>(a);   // const reference (also valid on non-const any)

try {
    float& f = prime::any_cast<float>(a); // throws prime::bad_any_cast — wrong type
} catch (const prime::bad_any_cast& e) {
    std::cerr << e.what() << "\n";
}
```

### Pointer cast — returns nullptr on mismatch, never throws

```cpp
prime::any a = 3.14;

double* p = prime::any_cast<double>(&a);    // non-null — correct type
float*  q = prime::any_cast<float>(&a);     // nullptr  — wrong type

if (double* d = prime::any_cast<double>(&a))
    std::cout << "value: " << *d << "\n";
```

The pointer overloads accept null — `any_cast<T>(nullptr)` returns `nullptr` safely.

### Casting references to avoid copies

For large stored types, use `const T&` to avoid copying the value out:

```cpp
prime::any a = std::vector<std::string>{"alpha", "beta", "gamma"};

const auto& v = prime::any_cast<const std::vector<std::string>&>(a);
// v is a reference into the stored value — no copy
```

---

## Inspecting State

```cpp
prime::any a = 42;

a.has_value();   // true — holds a value
a.type();        // returns the type_token for int

a.reset();

a.has_value();   // false — empty
a.type();        // 0
```

### Type-safe dispatch without casting

Compare `type()` against `prime::detail::token_for<T>()` to branch on type without a try/catch:

```cpp
prime::any a = 3.14f;

if (a.type() == prime::detail::token_for<float>())
    std::cout << "float: " << prime::any_cast<float>(a) << "\n";
else if (a.type() == prime::detail::token_for<int>())
    std::cout << "int: " << prime::any_cast<int>(a) << "\n";
else
    std::cout << "unknown type\n";
```

---

## Common Patterns

### Heterogeneous parameter passing

`prime::any` is well suited to passing typed values through interfaces that cannot be templated — for example, a job system's user data or a notification payload:

```cpp
void process(prime::any data)
{
    if (data.type() == prime::detail::token_for<int>())
    {
        int n = prime::any_cast<int>(data);
        // handle int case
    }
    else if (data.type() == prime::detail::token_for<std::string>())
    {
        const std::string& s = prime::any_cast<const std::string&>(data);
        // handle string case
    }
}
```

### Optional values

An empty `any` is a natural sentinel for "no value provided":

```cpp
void submit_job(prime::any data = {})
{
    if (data.has_value())
    {
        // process data
    }
}

submit_job();             // no data
submit_job(std::string("context"));  // with data
```

### Heterogeneous maps

Pack multiple typed values into a single `any` using a `std::map`:

```cpp
std::map<std::string, prime::any> params;
params["id"]     = 1001;
params["name"]   = std::string("widget");
params["weight"] = 4.5f;

// Retrieve
int id         = prime::any_cast<int>        (params.at("id"));
const auto& nm = prime::any_cast<const std::string&>(params.at("name"));
float weight   = prime::any_cast<float>      (params.at("weight"));
```

---

## Error Handling

`prime::bad_any_cast` is thrown when:
- The `any` is empty and a reference cast is attempted.
- The requested type does not match the stored type.

The pointer-returning overloads never throw — they return `nullptr` on any failure condition including null input.

```cpp
prime::any a;   // empty

try {
    int n = prime::any_cast<int>(a);   // throws — empty
} catch (const prime::bad_any_cast& e) {
    std::cerr << e.what() << "\n";     // "prime::bad_any_cast: type mismatch"
}

int* p = prime::any_cast<int>(&a);    // nullptr — no throw
```

---

## Thread Safety Reference

`prime::any` itself provides no thread safety. Concurrent reads from multiple threads are safe (all `const` operations are non-mutating). Concurrent writes, or any mix of reads and writes, require external synchronisation.

The internal `std::shared_ptr<void>` reference count is thread-safe, so copying and destroying `any` objects concurrently is safe — but accessing or modifying the *stored value* concurrently is not.

---

## Limitations

- **No small-buffer optimisation** — Every stored value is heap-allocated via `make_shared`, regardless of size. This is a deliberate trade-off for cross-boundary safety. For performance-critical hot paths where allocation cost matters, consider passing values directly rather than through `prime::any`.
- **Token stability** — Type tokens are stable within a single build but are not stable across builds or compiler versions. Do not persist tokens to disk or compare them across processes.
- **No `emplace`** — There is no in-place construction equivalent to `std::any::emplace`. Construct the value first and assign or move it in.

---

## Summary — Typical Workflow

1. Construct a `prime::any` by assigning or constructing from a value
2. Pass it through any interface as a typeless container
3. Check `has_value()` before casting if the `any` may be empty
4. Use the pointer-returning `any_cast` overloads when you want a branch rather than an exception
5. Use `const T&` casts for large types to avoid copies
6. Call `reset()` to release the stored value explicitly; otherwise the destructor handles it

`prime::any` is the payload type used throughout the Prime framework — in `prime::threadpool` for per-job user data, in `prime::handle` for owner lifetime tracking, and in `prime::notification` for notification payloads. Understanding it well makes all three systems easier to use.
