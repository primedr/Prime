# Prime Value User Guide

## Introduction

`prime::value` is a self-describing tree value: null, a boolean, a 64-bit integer, a double, a string, bytes, an array of values, or a map of string keys to values. It converts losslessly to and from **CBOR** (compact binary, RFC 8949) and **JSON** (readable text).

Prime uses it to carry payloads between stores over the network: every payload type is turned into a `prime::value` by a **codec**, encoded, and turned back into the same C++ type at the other end. It is equally useful on its own wherever an application needs structured data that can be written, read back exactly, and checked against limits when it comes from somewhere untrusted.

This guide assumes familiarity with C++17.

**Key includes:**

```cpp
#include "prime_value.h"   // prime::value, decode_limits
#include "prime_cbor.h"    // prime::cbor::encode / decode
#include "prime_json.h"    // prime::json::encode / decode
#include "prime_codec.h"   // codec_registry
using namespace prime;
```

---

## Core Concepts

- **Kinds.** A value holds exactly one of eight kinds: `NUL`, `BOOLEAN`, `INTEGER` (signed 64-bit), `REAL` (double), `STRING` (UTF-8), `BYTES`, `ARRAY`, `MAP`.
- **Maps are sorted.** Map keys are kept in sorted order, so the same content always encodes to the same bytes or text.
- **Integers and reals stay distinct.** `17` and `17.0` are different values, and both encodings keep them apart.
- **Lossless.** A value encoded as CBOR or JSON decodes back to an equal value, including integers beyond what JSON readers usually hold, byte strings, infinities and NaN.
- **Safe decoding.** Decoders never throw, and reject malformed input and anything beyond the `decode_limits` before allocating.

---

## Building Values

```cpp
value nothing;                       // NUL
value flag(true);                    // BOOLEAN
value count(42);                     // INTEGER (any integer type up to 64 bits)
value ratio(0.75);                   // REAL
value name("Ada");                   // STRING
value blob(value::bytes_t{0x01, 0xff});

value list = value::array();         // empty ARRAY
list.push_back(1);
list.push_back("two");

value player;                        // NUL becomes a MAP on first use of []
player["name"]  = "Ada";
player["score"] = 1200;
player["tags"]  = value(value::array_t{ value("fast"), value("new") });
```

`push_back` turns a NUL value into an array; `operator[]` with a string key turns a NUL value into a map. Unsigned integers above the largest signed 64-bit value are refused with an exception.

When building nested arrays from braced lists, wrap each inner array in `value(...)`. A braced list holding one element of the vector's own type is a copy under C++ rules, not a nested array:

```cpp
value nested(value::array_t{ value(value::array_t{ value::array() }) });   // [[[]]]
```

---

## Reading Values

**Checking the kind:**

```cpp
if (v.is_map()) { /* ... */ }
switch (v.type()) {
    case value::kind::INTEGER: /* ... */ break;
    default: break;
}
```

**Throwing accessors** — throw `std::runtime_error` (or `std::out_of_range`) if the kind or key is wrong:

```cpp
int64_t score = player.at("score").as_int();
const std::string& who = player.at("name").as_string();
const value& first_tag = player.at("tags").at(0);
```

**Non-throwing accessors** — for input you don't control:

```cpp
if (const value* s = player.find("score"))
    if (auto n = s->get_int())
        use(*n);

std::optional<double> r = v.get_real();
const std::string* text = v.get_string();     // nullptr if not a string
```

**Comparing.** `==` compares deeply: kinds and contents must match, so `value(17) == value(17.0)` is `false`.

---

## CBOR

```cpp
std::vector<uint8_t> bytes = cbor::encode(player);

std::string error;
std::optional<value> back = cbor::decode(bytes, decode_limits{}, &error);
if (!back) std::cerr << "bad input: " << error << "\n";
```

Encoding is **deterministic** (RFC 8949 section 4.2.1): integers, lengths and floating-point numbers use their shortest exact form (including half precision), lengths are always definite, and map keys are ordered by their encoded bytes. The same value always produces the same bytes, so encoded values can be compared or hashed.

Decoding accepts any well-formed CBOR that `prime::value` can represent. It rejects tags, indefinite lengths, `undefined`, integers that don't fit in 64 signed bits, non-text map keys, duplicate keys, invalid UTF-8, trailing bytes, and anything beyond the limits.

---

## JSON

```cpp
std::string text = json::encode(player);
// {"name":"Ada","score":1200,"tags":["fast","new"]}

std::optional<value> back = json::decode(text);
```

The encoding is lossless, so a value survives a round trip exactly. Where plain JSON can't say something, a one-key object is used:

| Value | Written as |
| --- | --- |
| Integer beyond ±2^53 (which many JSON readers can't hold exactly) | `{"$i":"9007199254740993"}` |
| Byte string | `{"$b":"<base64>"}` |
| Infinity, negative infinity, NaN | `{"$f":"inf"}`, `{"$f":"-inf"}`, `{"$f":"nan"}` |
| Map key starting with `$` | written with one extra `$`, so it never looks like the forms above |

Reals always contain a `.` or an exponent, so `17.0` stays a real. Map keys are written in sorted order, so the same value always produces the same text. Reals are written in the shortest form that reads back exactly, and read correctly whatever the process's locale.

Decoding never throws. It rejects malformed JSON, invalid UTF-8, duplicate keys, integers outside 64 signed bits, trailing text, and anything beyond the limits.

---

## Decode Limits

Input from a file, a network or another process may be malformed or hostile. Every decoder checks `decode_limits` before allocating:

| Field | Default | Limits |
| --- | --- | --- |
| `max_depth` | 32 | Deepest nesting of arrays and maps |
| `max_string` | 1 MiB | Longest string or byte string |
| `max_items` | 65,536 | Most entries in one array or map |
| `max_total` | 16 MiB | Largest whole input |
| `max_total_items` | 1,048,576 | Most values in the whole input (`max_items` limits each array or map; this limits them all together, so many small containers can't expand a small input into a huge tree) |

```cpp
decode_limits tight;
tight.max_total = 64 * 1024;
auto v = cbor::decode(untrusted_bytes, tight);
```

---

## Codecs

A **codec** turns one C++ type into a `prime::value` and back. Prime's networking uses codecs to send payloads; the registry is process-wide and thread-safe.

**Built in:** `bool`, the fixed-width integers, `float`, `double`, `std::string`, `std::vector<uint8_t>` and `prime::value`. Integers are named on the wire by width and sign (`prime.int32`, `prime.uint64`, …); `long`, `long long` and their unsigned forms encode under the matching fixed-width name and are received as the fixed-width type.

**Adding a type:**

```cpp
struct position { double x, y; };

codec_registry::instance().add<position>("app.position", 1,
    // encode: the type to a value
    [](const position& p) {
        return value(value::map_t{ {"x", value(p.x)}, {"y", value(p.y)} });
    },
    // decode: a value (and the version it was written with) back to the type, or nothing
    [](const value& v, uint32_t /*version*/) -> std::optional<position> {
        auto x = v.find("x"); auto y = v.find("y");
        if (!x || !y || !x->get_real() || !y->get_real()) return std::nullopt;
        return position{ *x->get_real(), *y->get_real() };
    });
```

- The **wire name** identifies the type between builds and machines. Keep it stable, and prefix it with your application's name.
- The **version** is sent with every payload. Raise it when the encoding changes, and accept older versions in `decode` so stores running an older build can still be read.
- `add` returns `false` if the type or the wire name is already registered.
- Return `std::nullopt` from `decode` for input that doesn't make sense; the payload is then rejected rather than half-built.
- Register the same codecs in every process that exchanges the type, once, at start-up.

**Looking codecs up** (rarely needed by applications):

```cpp
const codec* c = codec_registry::instance().find("app.position");
```
