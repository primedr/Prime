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
#include <vector>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief   CBOR (RFC 8949) encoding and decoding of prime::value.
///
/// Encoding is deterministic (RFC 8949 section 4.2.1): integers, lengths and
/// floating-point numbers use their shortest exact form, lengths are always
/// definite, and map keys are ordered by their encoded bytes. The same value
/// therefore always produces the same bytes.
///
/// Decoding accepts any well-formed CBOR that prime::value can represent and
/// never throws. It rejects tags, indefinite lengths, undefined, integers that
/// don't fit in 64 signed bits, non-text map keys, duplicate keys, invalid
/// UTF-8, trailing bytes, and anything beyond the given decode_limits.
///
namespace cbor
{

/// @brief Append the CBOR encoding of a value to out
void encode ( const value &val, std::vector<uint8_t> &out );
/// @brief Return the CBOR encoding of a value
std::vector<uint8_t> encode ( const value &val );

/// @brief Decode one CBOR item that must fill the whole input; on failure returns nothing and sets err if given
std::optional<value> decode ( const uint8_t *data, size_t len, const decode_limits &limits = {}, std::string *err = nullptr ) noexcept;
/// @brief Decode one CBOR item that must fill the whole input; on failure returns nothing and sets err if given
std::optional<value> decode ( const std::vector<uint8_t> &data, const decode_limits &limits = {}, std::string *err = nullptr ) noexcept;

}

}
