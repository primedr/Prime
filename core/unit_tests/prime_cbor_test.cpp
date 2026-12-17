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

#include <prime_cbor.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace prime;

// ────────────────────────────────────────────────────────────────────────────────
// Helpers
// ────────────────────────────────────────────────────────────────────────────────

static std::string hex_of(const std::vector<uint8_t>& data)
{
    std::string out;
    char buf[3];
    for (uint8_t b : data)
    {
        std::snprintf(buf, sizeof(buf), "%02x", b);
        out += buf;
    }
    return out;
}

static std::vector<uint8_t> from_hex(const std::string& hex)
{
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    return out;
}

static bool decodes_to(const std::string& hex, const value& expected)
{
    auto v = cbor::decode(from_hex(hex));
    return v && *v == expected;
}

static bool rejected(const std::string& hex, const decode_limits& limits = {})
{
    std::string err;
    auto v = cbor::decode(from_hex(hex), limits, &err);
    return !v && !err.empty();
}

// ────────────────────────────────────────────────────────────────────────────────
// RFC 8949 Appendix A examples
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("CBOR encodes the RFC 8949 Appendix A examples", "[cbor][rfc]")
{
    struct example { value v; std::string hex; };

    value map1; map1["a"] = 1; map1["b"] = value::array_t{2, 3};
    value map_in_array; map_in_array["b"] = "c";
    value::array_t twenty_five;
    for (int i = 1; i <= 25; ++i) twenty_five.push_back(i);

    const std::vector<example> examples =
    {
        { 0, "00" }, { 1, "01" }, { 10, "0a" }, { 23, "17" }, { 24, "1818" }, { 25, "1819" },
        { 100, "1864" }, { 1000, "1903e8" }, { 1000000, "1a000f4240" },
        { int64_t(1000000000000), "1b000000e8d4a51000" },
        { -1, "20" }, { -10, "29" }, { -100, "3863" }, { -1000, "3903e7" },
        { 0.0, "f90000" }, { -0.0, "f98000" }, { 1.0, "f93c00" }, { 1.1, "fb3ff199999999999a" },
        { 1.5, "f93e00" }, { 65504.0, "f97bff" }, { 100000.0, "fa47c35000" },
        { 3.4028234663852886e+38, "fa7f7fffff" }, { 1.0e+300, "fb7e37e43c8800759c" },
        { 5.960464477539063e-8, "f90001" }, { 0.00006103515625, "f90400" }, { -4.0, "f9c400" },
        { -4.1, "fbc010666666666666" },
        { std::numeric_limits<double>::infinity(), "f97c00" },
        { -std::numeric_limits<double>::infinity(), "f9fc00" },
        { false, "f4" }, { true, "f5" }, { value(), "f6" },
        { value::bytes_t{}, "40" }, { value::bytes_t{1, 2, 3, 4}, "4401020304" },
        { "", "60" }, { "a", "6161" }, { "IETF", "6449455446" }, { "\"\\", "62225c" },
        { "\xc3\xbc", "62c3bc" }, { "\xe6\xb0\xb4", "63e6b0b4" },
        { value::array(), "80" }, { value::array_t{1, 2, 3}, "83010203" },
        { value::array_t{1, value::array_t{2, 3}, value::array_t{4, 5}}, "8301820203820405" },
        { value(twenty_five), "98190102030405060708090a0b0c0d0e0f101112131415161718181819" },
        { value::map(), "a0" }, { map1, "a26161016162820203" },
        { value::array_t{"a", map_in_array}, "826161a161626163" },
    };

    for (const auto& ex : examples)
    {
        INFO("expected " << ex.hex);
        REQUIRE(hex_of(cbor::encode(ex.v)) == ex.hex);
        REQUIRE(decodes_to(ex.hex, ex.v));
    }
}

TEST_CASE("CBOR decodes NaN and non-shortest forms", "[cbor][rfc]")
{
    auto nan = cbor::decode(from_hex("f97e00"));
    REQUIRE(nan);
    REQUIRE(std::isnan(nan->as_real()));
    REQUIRE(hex_of(cbor::encode(value(std::numeric_limits<double>::quiet_NaN()))) == "f97e00");

    // Valid but not shortest: accepted when decoding
    REQUIRE(decodes_to("1800", value(0)));
    REQUIRE(decodes_to("fb3ff8000000000000", value(1.5)));
    REQUIRE(decodes_to("fa3fc00000", value(1.5)));
}

// ────────────────────────────────────────────────────────────────────────────────
// Deterministic encoding
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("CBOR map keys are ordered by encoded bytes", "[cbor][deterministic]")
{
    value m;
    m["aa"] = 1;
    m["z"]  = 2;
    m["b"]  = 3;

    // Shorter keys first, then bytewise: "b", "z", "aa"
    REQUIRE(hex_of(cbor::encode(m)) == "a3616203617a0262616101");
}

TEST_CASE("CBOR encodes equal values identically regardless of build order", "[cbor][deterministic]")
{
    value a; a["x"] = 1; a["y"] = "two"; a["z"]["inner"] = 3.5;
    value b; b["z"]["inner"] = 3.5; b["y"] = "two"; b["x"] = 1;
    REQUIRE(cbor::encode(a) == cbor::encode(b));
}

// ────────────────────────────────────────────────────────────────────────────────
// Round trips
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("CBOR round-trips nested values and integer extremes", "[cbor][roundtrip]")
{
    value v;
    v["min"]   = std::numeric_limits<int64_t>::min();
    v["max"]   = std::numeric_limits<int64_t>::max();
    v["real"]  = 3.141592653589793;
    v["tiny"]  = 1.0e-310;
    v["bytes"] = value::bytes_t(300, 0xAB);
    v["text"]  = std::string(70000, 'q');
    v["list"]  = value::array_t{ value(), true, -1, "x", value::map() };

    auto back = cbor::decode(cbor::encode(v));
    REQUIRE(back);
    REQUIRE(*back == v);
}

// ────────────────────────────────────────────────────────────────────────────────
// Rejection
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("CBOR rejects malformed and unsupported input", "[cbor][reject]")
{
    REQUIRE(rejected(""));                      // empty
    REQUIRE(rejected("19"));                    // truncated argument
    REQUIRE(rejected("6461"));                  // truncated string
    REQUIRE(rejected("830102"));                // array missing an item
    REQUIRE(rejected("0101"));                  // trailing bytes
    REQUIRE(rejected("9f01ff"));                // indefinite-length array
    REQUIRE(rejected("5f4101ff"));              // indefinite-length bytes
    REQUIRE(rejected("c11a514b67b0"));          // tag
    REQUIRE(rejected("f7"));                    // undefined
    REQUIRE(rejected("1c"));                    // reserved additional information
    REQUIRE(rejected("1bffffffffffffffff"));    // unsigned above INT64_MAX
    REQUIRE(rejected("3bffffffffffffffff"));    // negative below INT64_MIN
    REQUIRE(rejected("a10101"));                // non-text map key
    REQUIRE(rejected("a2616101616102"));        // duplicate map key
    REQUIRE(rejected("62c328"));                // invalid UTF-8
    REQUIRE(rejected("63eda080"));              // UTF-8 encoded surrogate
}

TEST_CASE("CBOR enforces decode limits", "[cbor][limits]")
{
    decode_limits tight;
    tight.max_depth  = 2;
    tight.max_string = 3;
    tight.max_items  = 2;
    tight.max_total  = 8;

    // Each level wrapped in value(...): a braced list holding one element of the
    // vector's own type is a copy under C++ rules (CWG 1467), not a nested array
    REQUIRE(decodes_to("818180", value(value::array_t{ value(value::array_t{ value::array() }) })));
    REQUIRE(rejected("81818180", tight));       // depth 3
    REQUIRE(rejected("6461626364", tight));     // string of 4
    REQUIRE(rejected("83010203", tight));       // 3 items
    REQUIRE(rejected("8901020304050607080900", tight));  // input larger than 8 bytes

    REQUIRE(rejected("9b00000000ffffffff"));    // huge count, tiny input: no giant allocation

    // The whole input's values are limited too, not just each container's entries
    decode_limits few;
    few.max_total_items = 4;
    REQUIRE(decodes_to("83010203", value(value::array_t{ value(1), value(2), value(3) })));
    REQUIRE(cbor::decode(from_hex("83010203"), few));          // array + 3 integers = 4 values
    REQUIRE(rejected("8301028101", few));                       // [1, 2, [1]] = 5 values
}

TEST_CASE("CBOR decoder never throws on random input", "[cbor][robust]")
{
    std::mt19937 rng(12345);
    std::uniform_int_distribution<int> byte(0, 255);
    std::uniform_int_distribution<int> length(0, 64);

    for (int round = 0; round < 20000; ++round)
    {
        std::vector<uint8_t> junk(static_cast<size_t>(length(rng)));
        for (auto& b : junk) b = static_cast<uint8_t>(byte(rng));

        REQUIRE_NOTHROW(cbor::decode(junk));
    }
}
