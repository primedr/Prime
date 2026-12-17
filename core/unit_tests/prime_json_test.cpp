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

#include <prime_json.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <string>

using namespace prime;

// ────────────────────────────────────────────────────────────────────────────────
// Helpers
// ────────────────────────────────────────────────────────────────────────────────

static bool rejected(const std::string& text, const decode_limits& limits = {})
{
    std::string err;
    auto v = json::decode(text, limits, &err);
    return !v && !err.empty();
}

static bool round_trips(const value& v)
{
    auto back = json::decode(json::encode(v));
    return back && *back == v;
}

// ────────────────────────────────────────────────────────────────────────────────
// Encoding
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("JSON encodes plain values", "[json][encode]")
{
    REQUIRE(json::encode(value()) == "null");
    REQUIRE(json::encode(value(true)) == "true");
    REQUIRE(json::encode(value(false)) == "false");
    REQUIRE(json::encode(value(-42)) == "-42");
    REQUIRE(json::encode(value(2.5)) == "2.5");
    REQUIRE(json::encode(value("a\"b\\c\n")) == "\"a\\\"b\\\\c\\n\"");
    REQUIRE(json::encode(value(value::array_t{1, "x"})) == "[1,\"x\"]");

    value m; m["b"] = 1; m["a"] = 2;
    REQUIRE(json::encode(m) == "{\"a\":2,\"b\":1}");    // keys sorted
}

TEST_CASE("JSON keeps whole-number reals as reals", "[json][encode]")
{
    REQUIRE(json::encode(value(17.0)) == "17.0");
    REQUIRE(json::encode(value(-0.0)) == "-0.0");
    REQUIRE(json::encode(value(1e21)) == "1e+21");

    auto back = json::decode("17.0");
    REQUIRE(back);
    REQUIRE(back->is_real());
}

TEST_CASE("JSON special forms for large integers, bytes and non-finite reals", "[json][encode]")
{
    REQUIRE(json::encode(value(int64_t(9007199254740992))) == "9007199254740992");
    REQUIRE(json::encode(value(int64_t(9007199254740993))) == "{\"$i\":\"9007199254740993\"}");
    REQUIRE(json::encode(value(std::numeric_limits<int64_t>::min())) == "{\"$i\":\"-9223372036854775808\"}");
    REQUIRE(json::encode(value(value::bytes_t{1, 2, 3, 250})) == "{\"$b\":\"AQID+g==\"}");
    REQUIRE(json::encode(value(std::numeric_limits<double>::infinity())) == "{\"$f\":\"inf\"}");

    value dollar; dollar["$i"] = "not special";
    REQUIRE(json::encode(dollar) == "{\"$$i\":\"not special\"}");
}

// ────────────────────────────────────────────────────────────────────────────────
// Round trips
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("JSON round-trips every kind exactly", "[json][roundtrip]")
{
    REQUIRE(round_trips(value()));
    REQUIRE(round_trips(value(true)));
    REQUIRE(round_trips(value(std::numeric_limits<int64_t>::max())));
    REQUIRE(round_trips(value(std::numeric_limits<int64_t>::min())));
    REQUIRE(round_trips(value(0.1)));
    REQUIRE(round_trips(value(3.141592653589793)));
    REQUIRE(round_trips(value(1.0e-310)));
    REQUIRE(round_trips(value(-std::numeric_limits<double>::infinity())));
    REQUIRE(round_trips(value("h\xc3\xa9llo \xf0\x9f\x98\x80")));
    REQUIRE(round_trips(value(std::string("ctrl\x01\x1f"))));
    REQUIRE(round_trips(value(value::bytes_t{})));
    REQUIRE(round_trips(value(value::bytes_t{0, 255, 1})));
    REQUIRE(round_trips(value(value::bytes_t{9, 8})));

    value nested;
    nested["$i"] = "looks special";
    nested["$"] = 1;
    nested["list"] = value::array_t{ value::map(), value::array(), 2.0, 2 };
    REQUIRE(round_trips(nested));

    auto nan = json::decode(json::encode(value(std::nan(""))));
    REQUIRE(nan);
    REQUIRE(std::isnan(nan->as_real()));
}

// ────────────────────────────────────────────────────────────────────────────────
// Decoding
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("JSON decodes escapes and whitespace", "[json][decode]")
{
    auto v = json::decode(" { \"a\" : [ 1 , 2.5e1 , \"\\u00e9\\ud83d\\ude00\\/\" ] } ");
    REQUIRE(v);
    REQUIRE((*v)["a"][0].as_int() == 1);
    REQUIRE((*v)["a"][1].as_real() == 25.0);
    REQUIRE((*v)["a"][2].as_string() == "\xc3\xa9\xf0\x9f\x98\x80/");
}

TEST_CASE("JSON rejects malformed input", "[json][reject]")
{
    REQUIRE(rejected(""));
    REQUIRE(rejected("{"));
    REQUIRE(rejected("[1,]"));
    REQUIRE(rejected("{\"a\":1,}"));
    REQUIRE(rejected("{\"a\" 1}"));
    REQUIRE(rejected("01"));
    REQUIRE(rejected("1."));
    REQUIRE(rejected("-"));
    REQUIRE(rejected("tru"));
    REQUIRE(rejected("1 2"));                               // trailing text
    REQUIRE(rejected("\"unterminated"));
    REQUIRE(rejected("\"bad \\x escape\""));
    REQUIRE(rejected("\"raw\ncontrol\""));
    REQUIRE(rejected("\"\\ud83d\""));                       // unpaired surrogate
    REQUIRE(rejected("\"\xc3\x28\""));                      // invalid UTF-8
    REQUIRE(rejected("{\"a\":1,\"a\":2}"));                 // duplicate key
    REQUIRE(rejected("9223372036854775808"));               // above INT64_MAX
    REQUIRE(rejected("1e999"));                             // real out of range
    REQUIRE(rejected("{\"$i\":\"12x\"}"));
    REQUIRE(rejected("{\"$b\":\"abc\"}"));                  // bad base64 length
    REQUIRE(rejected("{\"$f\":\"huge\"}"));
}

TEST_CASE("JSON enforces decode limits", "[json][limits]")
{
    decode_limits tight;
    tight.max_depth  = 2;
    tight.max_string = 3;
    tight.max_items  = 2;
    tight.max_total  = 20;

    REQUIRE(json::decode("[[[]]]", tight));
    REQUIRE(rejected("[[[[]]]]", tight));
    REQUIRE(rejected("\"abcd\"", tight));
    REQUIRE(rejected("[1,2,3]", tight));

    decode_limits few;
    few.max_total_items = 4;
    REQUIRE(json::decode("[1,2,3]", few));                      // array + 3 numbers = 4 values
    REQUIRE(rejected("[1,2,[1]]", few));                        // 5 values
    REQUIRE(rejected("{\"a\":1,\"b\":2,\"c\":3}", tight));
    REQUIRE(rejected("[\"0123456789012345678901234\"]", tight));
}

TEST_CASE("JSON decoder never throws on random input", "[json][robust]")
{
    const std::string alphabet = "{}[]:,\"\\ 0123456789.eE+-truefalsnl$ib\xc3\xa9\x01";
    std::mt19937 rng(54321);
    std::uniform_int_distribution<size_t> pick(0, alphabet.size() - 1);
    std::uniform_int_distribution<int> length(0, 40);

    for (int round = 0; round < 20000; ++round)
    {
        std::string junk;
        const int n = length(rng);
        for (int k = 0; k < n; ++k) junk += alphabet[pick(rng)];

        REQUIRE_NOTHROW(json::decode(junk));
    }
}
