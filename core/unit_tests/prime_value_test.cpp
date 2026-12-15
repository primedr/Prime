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

#include <prime_value.h>

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

using namespace prime;

TEST_CASE("value holds each kind", "[value][basic]")
{
    REQUIRE(value().is_null());
    REQUIRE(value(true).is_bool());
    REQUIRE(value(42).is_int());
    REQUIRE(value(int64_t(-7)).is_int());
    REQUIRE(value(uint8_t(200)).is_int());
    REQUIRE(value(1.5).is_real());
    REQUIRE(value(2.5f).is_real());
    REQUIRE(value("text").is_string());
    REQUIRE(value(std::string("text")).is_string());
    REQUIRE(value(value::bytes_t{1, 2}).is_bytes());
    REQUIRE(value::array().is_array());
    REQUIRE(value::map().is_map());

    REQUIRE(value(42).type() == value::kind::INTEGER);
    REQUIRE(value("x").type() == value::kind::STRING);
}

TEST_CASE("value throwing accessors", "[value][access]")
{
    REQUIRE(value(true).as_bool() == true);
    REQUIRE(value(-3).as_int() == -3);
    REQUIRE(value(2.25).as_real() == 2.25);
    REQUIRE(value(4).as_real() == 4.0);
    REQUIRE(value("hi").as_string() == "hi");
    REQUIRE(value(value::bytes_t{7}).as_bytes() == value::bytes_t{7});

    REQUIRE_THROWS_AS(value("hi").as_int(), std::runtime_error);
    REQUIRE_THROWS_AS(value(1).as_string(), std::runtime_error);
    REQUIRE_THROWS_AS(value().as_bool(), std::runtime_error);
    REQUIRE_THROWS_AS(value(1).as_map(), std::runtime_error);
    REQUIRE_THROWS_AS(value(1).as_array(), std::runtime_error);
    REQUIRE_THROWS_AS(value("x").as_real(), std::runtime_error);
}

TEST_CASE("value non-throwing accessors", "[value][access]")
{
    REQUIRE(value(true).get_bool() == true);
    REQUIRE_FALSE(value(1).get_bool().has_value());
    REQUIRE(value(9).get_int() == 9);
    REQUIRE_FALSE(value(9.0).get_int().has_value());
    REQUIRE(value(9).get_real() == 9.0);
    REQUIRE(value("s").get_string() != nullptr);
    REQUIRE(value(1).get_string() == nullptr);
    REQUIRE(value(1).get_bytes() == nullptr);
    REQUIRE(value(1).get_array() == nullptr);
    REQUIRE(value(1).get_map() == nullptr);
}

TEST_CASE("value unsigned integers above INT64_MAX are refused", "[value][range]")
{
    REQUIRE(value(uint64_t(std::numeric_limits<int64_t>::max())).as_int() == std::numeric_limits<int64_t>::max());
    REQUIRE_THROWS_AS(value(std::numeric_limits<uint64_t>::max()), std::out_of_range);
}

TEST_CASE("value builds nested maps and arrays", "[value][nesting]")
{
    value root;
    root["name"] = "orc";
    root["hp"] = 12;
    root["pos"]["x"] = 3;
    root["pos"]["y"] = -4;
    root["tags"].push_back("hostile");
    root["tags"].push_back("green");

    REQUIRE(root.is_map());
    REQUIRE(root.size() == 4);
    REQUIRE(root["pos"]["y"].as_int() == -4);
    REQUIRE(root["tags"][1].as_string() == "green");
    REQUIRE(root["tags"].size() == 2);
    REQUIRE(root["tags"][0].as_string() == "hostile");
    REQUIRE_THROWS_AS(root["tags"][-1], std::out_of_range);
    REQUIRE_THROWS_AS(root["tags"][5], std::out_of_range);

    const value& frozen = root;
    REQUIRE(frozen.at("hp").as_int() == 12);
    REQUIRE(frozen.at("tags").at(1).as_string() == "green");
    REQUIRE_THROWS_AS(frozen.at("missing"), std::out_of_range);
    REQUIRE_THROWS_AS(frozen.at("tags").at(9), std::out_of_range);
    REQUIRE_THROWS_AS(frozen.at(0), std::out_of_range);      // a map, not an array

    REQUIRE(root.find("hp") != nullptr);
    REQUIRE(root.find("missing") == nullptr);
    REQUIRE(value(1).find("hp") == nullptr);
}

TEST_CASE("value equality is deep and kind-sensitive", "[value][equality]")
{
    value a; a["k"] = value::array_t{1, "two", 3.0};
    value b; b["k"] = value::array_t{1, "two", 3.0};
    value c; c["k"] = value::array_t{1, "two", 3};

    REQUIRE(a == b);
    REQUIRE(a != c);                    // 3.0 (real) differs from 3 (integer)
    REQUIRE(value(1) != value(true));
    REQUIRE(value() == value());
}

TEST_CASE("value size", "[value][size]")
{
    REQUIRE(value("abcd").size() == 4);
    REQUIRE(value(value::bytes_t{1, 2, 3}).size() == 3);
    REQUIRE(value(5).size() == 0);
    REQUIRE(value().size() == 0);
}
