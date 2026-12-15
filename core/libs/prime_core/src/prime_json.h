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

#pragma once

#include "prime_value.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief   JSON encoding and decoding of prime::value.
///
/// The encoding is lossless, so a value survives a round trip exactly:
///   - integers beyond ±2^53 (which many JSON readers can't hold) are written as {"$i":"<digits>"}
///   - byte strings are written as {"$b":"<base64>"}
///   - reals always contain a '.' or an exponent, so 17.0 stays a real
///   - infinities and NaN, which JSON can't express, are written as {"$f":"inf"}, {"$f":"-inf"}, {"$f":"nan"}
///   - map keys that start with '$' are written with one extra '$', so they never look like the forms above
///   - map keys are written in sorted order, so the same value always produces the same text
///
/// Decoding never throws. It rejects malformed JSON, invalid UTF-8, duplicate
/// keys, integers outside 64 signed bits, trailing text, and anything beyond the
/// given decode_limits.
///
namespace json
{

/// @brief Return the JSON text for a value
std::string encode ( const value &val );

/// @brief Decode JSON text; on failure returns nothing and sets err if given
std::optional<value> decode ( std::string_view text, const decode_limits &limits = {}, std::string *err = nullptr ) noexcept;
/// @brief Decode JSON held in a byte buffer; on failure returns nothing and sets err if given
std::optional<value> decode ( const uint8_t *data, size_t len, const decode_limits &limits = {}, std::string *err = nullptr ) noexcept;

}

}
