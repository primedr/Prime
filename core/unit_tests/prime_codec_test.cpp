/// @copyright Copyright 2026 Stephen McCauley
///
/// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
/// documentation files (the “Software”), to deal in the Software without restriction, including without limitation
/// the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
/// to permit persons to whom the Software is furnished to do so, subject to the following conditions:
///
/// The above copyright notice and this permission notice shall be included in all copies or substantial portions
/// of the Software.
///
/// THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
/// INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
/// PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
/// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
/// AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
/// WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#include <catch2/catch_test_macros.hpp>

#include <prime_codec.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>

using namespace prime;

// ────────────────────────────────────────────────────────────────────────────────
// Helpers
// ────────────────────────────────────────────────────────────────────────────────

/// Encode a payload with its codec, then decode it by wire name, as a remote store would
template <typename T>
static std::optional<T> through_wire(const T& original, std::string* wire_name = nullptr)
{
    const codec* enc = codec_registry::instance().find(detail::token_for<T>());
    if (!enc) return std::nullopt;

    value encoded;
    if (!enc->encode(prime::any(original), encoded)) return std::nullopt;
    if (wire_name) *wire_name = enc->wire_name;

    const codec* dec = codec_registry::instance().find(enc->wire_name);
    if (!dec || !dec->decode) return std::nullopt;

    prime::any decoded;
    if (!dec->decode(encoded, enc->version, decoded)) return std::nullopt;

    const auto* typed = prime::any_cast<T>(&decoded);
    if (!typed) return std::nullopt;
    return *typed;
}

struct move_order
{
    int x = 0;
    int y = 0;
};

// ────────────────────────────────────────────────────────────────────────────────
// Built-in codecs
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("Built-in codecs round-trip", "[codec][builtin]")
{
    REQUIRE(through_wire(true) == true);
    REQUIRE(through_wire(int8_t(-128)) == int8_t(-128));
    REQUIRE(through_wire(int16_t(-32768)) == int16_t(-32768));
    REQUIRE(through_wire(int32_t(123456)) == int32_t(123456));
    REQUIRE(through_wire(std::numeric_limits<int64_t>::min()) == std::numeric_limits<int64_t>::min());
    REQUIRE(through_wire(uint8_t(255)) == uint8_t(255));
    REQUIRE(through_wire(uint16_t(65535)) == uint16_t(65535));
    REQUIRE(through_wire(uint32_t(4000000000u)) == uint32_t(4000000000u));
    REQUIRE(through_wire(std::numeric_limits<uint64_t>::max()) == std::numeric_limits<uint64_t>::max());
    REQUIRE(through_wire(uint64_t(5)) == uint64_t(5));
    REQUIRE(through_wire(1.25f) == 1.25f);
    REQUIRE(through_wire(2.5) == 2.5);
    REQUIRE(through_wire(std::string("hello")) == std::string("hello"));
    REQUIRE(through_wire(value::bytes_t{1, 2, 3}) == value::bytes_t{1, 2, 3});

    value v; v["k"] = value::array_t{1, "two"};
    REQUIRE(through_wire(v) == v);
}

TEST_CASE("Integer codecs are named by width and sign", "[codec][builtin]")
{
    std::string name;
    through_wire(int32_t(1), &name);   REQUIRE(name == "prime.int32");
    through_wire(int64_t(1), &name);   REQUIRE(name == "prime.int64");
    through_wire(uint16_t(1), &name);  REQUIRE(name == "prime.uint16");
    through_wire(1, &name);            REQUIRE(name == "prime.int32");

    // long long and long encode under the 64-bit name on every platform
    const codec* ll = codec_registry::instance().find(detail::token_for<long long>());
    REQUIRE(ll != nullptr);
    REQUIRE(ll->wire_name == "prime.int64");
    const codec* ul = codec_registry::instance().find(detail::token_for<unsigned long long>());
    REQUIRE(ul != nullptr);
    REQUIRE(ul->wire_name == "prime.uint64");
}

TEST_CASE("Integer codecs refuse values that don't fit", "[codec][builtin]")
{
    const codec* i8 = codec_registry::instance().find(std::string("prime.int8"));
    const codec* u8 = codec_registry::instance().find(std::string("prime.uint8"));
    REQUIRE(i8 != nullptr);
    REQUIRE(u8 != nullptr);

    prime::any out;
    REQUIRE_FALSE(i8->decode(value(200), 1, out));
    REQUIRE_FALSE(u8->decode(value(-1), 1, out));
    REQUIRE_FALSE(u8->decode(value("text"), 1, out));
    REQUIRE(u8->decode(value(7), 1, out));
    REQUIRE(prime::any_cast<uint8_t>(out) == 7);
}

TEST_CASE("Codec encode refuses a payload of the wrong type", "[codec][builtin]")
{
    const codec* str = codec_registry::instance().find(std::string("prime.string"));
    REQUIRE(str != nullptr);

    value out;
    REQUIRE_FALSE(str->encode(prime::any(42), out));
}

// ────────────────────────────────────────────────────────────────────────────────
// Application codecs
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("Application codecs can be added and are found both ways", "[codec][custom]")
{
    auto& reg = codec_registry::instance();

    static uint32_t seen_version = 0;

    // Registered once: Catch2 runs the test case again for each section
    static const bool added = reg.add<move_order>("test.move_order", 3,
        [](const move_order& m) { value v; v["x"] = m.x; v["y"] = m.y; return v; },
        [](const value& in, uint32_t version) -> std::optional<move_order>
        {
            seen_version = version;
            const value* x = in.find("x");
            const value* y = in.find("y");
            if (!x || !y || !x->is_int() || !y->is_int()) return std::nullopt;
            return move_order{ static_cast<int>(x->as_int()), static_cast<int>(y->as_int()) };
        });

    REQUIRE(added);
    REQUIRE(reg.find(detail::token_for<move_order>()) == reg.find(std::string("test.move_order")));

    auto back = through_wire(move_order{3, -4});
    REQUIRE(back);
    REQUIRE(back->x == 3);
    REQUIRE(back->y == -4);
    REQUIRE(seen_version == 3);

    SECTION("registering the same type again is refused")
    {
        REQUIRE_FALSE(reg.add<move_order>("test.move_order.v2", 1,
            [](const move_order&) { return value(); },
            [](const value&, uint32_t) -> std::optional<move_order> { return std::nullopt; }));
    }

    SECTION("registering the same wire name for another type is refused")
    {
        REQUIRE_FALSE(reg.add<char>("test.move_order", 1,
            [](const char&) { return value(); },
            [](const value&, uint32_t) -> std::optional<char> { return std::nullopt; }));
    }
}

TEST_CASE("Unknown types and wire names are not found", "[codec][custom]")
{
    struct never_registered {};
    REQUIRE(codec_registry::instance().find(detail::token_for<never_registered>()) == nullptr);
    REQUIRE(codec_registry::instance().find(std::string("nobody.registered.this")) == nullptr);
}
