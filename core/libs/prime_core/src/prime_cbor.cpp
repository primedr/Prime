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

#include "prime_cbor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

using namespace prime;

namespace
{

// CBOR major types
constexpr uint8_t MAJOR_UNSIGNED = 0;
constexpr uint8_t MAJOR_NEGATIVE = 1;
constexpr uint8_t MAJOR_BYTES    = 2;
constexpr uint8_t MAJOR_TEXT     = 3;
constexpr uint8_t MAJOR_ARRAY    = 4;
constexpr uint8_t MAJOR_MAP      = 5;
constexpr uint8_t MAJOR_TAG      = 6;
constexpr uint8_t MAJOR_SIMPLE   = 7;

///-----------------------------------------------------------------------------
/// Append a CBOR head (major type and argument) in its shortest form.
///
void put_head
(
    std::vector<uint8_t> &out,  ///< output buffer
    uint8_t major,              ///< major type 0..7
    uint64_t arg                ///< argument (value or length)
)
{
    const uint8_t mt = static_cast<uint8_t>(major << 5);

    if ( arg < 24 )
    {
        out.push_back(static_cast<uint8_t>(mt | arg));
    }
    else if ( arg <= 0xFF )
    {
        out.push_back(mt | 24);
        out.push_back(static_cast<uint8_t>(arg));
    }
    else if ( arg <= 0xFFFF )
    {
        out.push_back(mt | 25);
        for ( int s = 8; s >= 0; s -= 8 ) out.push_back(static_cast<uint8_t>(arg >> s));
    }
    else if ( arg <= 0xFFFFFFFFULL )
    {
        out.push_back(mt | 26);
        for ( int s = 24; s >= 0; s -= 8 ) out.push_back(static_cast<uint8_t>(arg >> s));
    }
    else
    {
        out.push_back(mt | 27);
        for ( int s = 56; s >= 0; s -= 8 ) out.push_back(static_cast<uint8_t>(arg >> s));
    }
}

///-----------------------------------------------------------------------------
/// Convert a float to IEEE 754 half precision if that is exact.
///
bool half_exact
(
    float f,        ///< value to convert
    uint16_t &half  ///< receives the half-precision bits
)
{
    uint32_t u = 0;
    std::memcpy(&u, &f, sizeof(u));

    const uint16_t sign = static_cast<uint16_t>((u >> 16) & 0x8000);
    const int32_t  exp  = static_cast<int32_t>((u >> 23) & 0xFF);
    const uint32_t mant = u & 0x7FFFFF;

    if ( exp == 0xFF )                      // infinity (NaN is handled by the caller)
    {
        if ( mant != 0 ) return false;
        half = static_cast<uint16_t>(sign | 0x7C00);
        return true;
    }

    if ( exp == 0 )                         // zero, or a float subnormal (too small for half)
    {
        if ( mant != 0 ) return false;
        half = sign;
        return true;
    }

    const int32_t e = exp - 127;

    if ( e > 15 )
    {
        return false;
    }

    if ( e >= -14 )                         // half normal
    {
        if ( mant & 0x1FFF ) return false;
        half = static_cast<uint16_t>(sign | ((e + 15) << 10) | (mant >> 13));
        return true;
    }

    if ( e >= -24 )                         // half subnormal
    {
        const uint32_t full  = 0x800000 | mant;
        const int32_t  shift = -(e + 1);

        if ( full & ((1u << shift) - 1) ) return false;
        half = static_cast<uint16_t>(sign | (full >> shift));
        return true;
    }

    return false;
}

///-----------------------------------------------------------------------------
/// Append a floating-point number in its shortest exact CBOR form.
///
void put_real
(
    std::vector<uint8_t> &out,  ///< output buffer
    double d                    ///< value to encode
)
{
    if ( std::isnan(d) )
    {
        out.insert(out.end(), { 0xF9, 0x7E, 0x00 });    // canonical NaN
        return;
    }

    const float f = static_cast<float>(d);

    if ( static_cast<double>(f) == d )
    {
        uint16_t h = 0;

        if ( half_exact(f, h) )
        {
            out.push_back(0xF9);
            out.push_back(static_cast<uint8_t>(h >> 8));
            out.push_back(static_cast<uint8_t>(h));
            return;
        }

        uint32_t u = 0;
        std::memcpy(&u, &f, sizeof(u));
        out.push_back(0xFA);
        for ( int s = 24; s >= 0; s -= 8 ) out.push_back(static_cast<uint8_t>(u >> s));
        return;
    }

    uint64_t u = 0;
    std::memcpy(&u, &d, sizeof(u));
    out.push_back(0xFB);
    for ( int s = 56; s >= 0; s -= 8 ) out.push_back(static_cast<uint8_t>(u >> s));
}

///-----------------------------------------------------------------------------
/// Append the CBOR encoding of a value.
///
void put_value
(
    std::vector<uint8_t> &out,  ///< output buffer
    const value &val            ///< value to encode
)
{
    switch ( val.type() )
    {
        case value::kind::NUL:
            out.push_back(0xF6);
            break;

        case value::kind::BOOLEAN:
            out.push_back(val.as_bool() ? 0xF5 : 0xF4);
            break;

        case value::kind::INTEGER:
        {
            const int64_t i = val.as_int();

            if ( i >= 0 )
                put_head(out, MAJOR_UNSIGNED, static_cast<uint64_t>(i));
            else
                put_head(out, MAJOR_NEGATIVE, ~static_cast<uint64_t>(i));     // -1 - i
            break;
        }

        case value::kind::REAL:
            put_real(out, val.as_real());
            break;

        case value::kind::STRING:
        {
            const std::string &s = val.as_string();
            put_head(out, MAJOR_TEXT, s.size());
            out.insert(out.end(), s.begin(), s.end());
            break;
        }

        case value::kind::BYTES:
        {
            const value::bytes_t &b = val.as_bytes();
            put_head(out, MAJOR_BYTES, b.size());
            out.insert(out.end(), b.begin(), b.end());
            break;
        }

        case value::kind::ARRAY:
        {
            const value::array_t &a = val.as_array();
            put_head(out, MAJOR_ARRAY, a.size());
            for ( const auto &item : a )
                put_value(out, item);
            break;
        }

        case value::kind::MAP:
        {
            // Deterministic order: by encoded key bytes, i.e. shorter keys first, then bytewise
            const value::map_t &m = val.as_map();
            std::vector<const std::pair<const std::string, value>*> entries;
            entries.reserve(m.size());

            for ( const auto &entry : m )
                entries.push_back(&entry);

            std::sort(entries.begin(), entries.end(), [](const auto *a, const auto *b)
            {
                if ( a->first.size() != b->first.size() )
                    return a->first.size() < b->first.size();

                return std::lexicographical_compare(
                    a->first.begin(), a->first.end(), b->first.begin(), b->first.end(),
                    [](char x, char y) { return static_cast<uint8_t>(x) < static_cast<uint8_t>(y); });
            });

            put_head(out, MAJOR_MAP, m.size());

            for ( const auto *entry : entries )
            {
                put_head(out, MAJOR_TEXT, entry->first.size());
                out.insert(out.end(), entry->first.begin(), entry->first.end());
                put_value(out, entry->second);
            }
            break;
        }
    }
}

///-----------------------------------------------------------------------------
/// Decodes one CBOR item from a buffer, checking limits as it goes.
///
class decoder
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Construct over a buffer
    decoder ( const uint8_t *data, size_t len, const decode_limits &limits )
    : data_(data), len_(len), limits_(limits) {}

    /// @brief Decode the next item
    std::optional<value> item ( size_t depth );
    /// @brief True once every byte has been consumed
    bool finished () const { return pos_ == len_; }
    /// @brief Description of the first error found
    const std::string& error () const { return error_; }

    private:
    //-------------------------------------------------------------------------

    /// @brief Record an error and return nothing
    std::optional<value> fail ( const char *what );
    /// @brief Read a head, returning false (with error set) if it is malformed or unsupported
    bool head ( uint8_t &major, uint8_t &info, uint64_t &arg );
    /// @brief Read a length-prefixed string body
    bool body ( uint64_t len, const uint8_t *&start );

    const uint8_t       *data_;         ///< input
    size_t               len_;          ///< input length
    size_t               pos_ = 0;      ///< read position
    const decode_limits &limits_;       ///< limits to enforce
    size_t               count_ = 0;    ///< values decoded so far (max_total_items)
    std::string          error_;        ///< first error found
};

///-----------------------------------------------------------------------------
///
std::optional<value> decoder::fail
(
    const char *what    ///< error description
)
{
    if ( error_.empty() )
        error_ = what;

    return std::nullopt;
}

///-----------------------------------------------------------------------------
///
bool decoder::head
(
    uint8_t &major,     ///< receives the major type
    uint8_t &info,      ///< receives the additional information
    uint64_t &arg       ///< receives the argument
)
{
    if ( pos_ >= len_ )
    {
        fail("cbor: unexpected end of input");
        return false;
    }

    const uint8_t initial = data_[pos_++];
    major = initial >> 5;
    info  = initial & 0x1F;

    if ( info < 24 )
    {
        arg = info;
        return true;
    }

    size_t bytes = 0;

    switch ( info )
    {
        case 24: bytes = 1; break;
        case 25: bytes = 2; break;
        case 26: bytes = 4; break;
        case 27: bytes = 8; break;
        case 31: fail("cbor: indefinite lengths are not supported"); return false;
        default: fail("cbor: reserved additional information"); return false;
    }

    if ( len_ - pos_ < bytes )
    {
        fail("cbor: unexpected end of input");
        return false;
    }

    arg = 0;

    for ( size_t k = 0; k < bytes; ++k )
        arg = (arg << 8) | data_[pos_++];

    return true;
}

///-----------------------------------------------------------------------------
///
bool decoder::body
(
    uint64_t len,               ///< body length
    const uint8_t *&start       ///< receives the start of the body
)
{
    if ( len > limits_.max_string )
    {
        fail("cbor: string longer than the limit");
        return false;
    }

    if ( len > len_ - pos_ )
    {
        fail("cbor: unexpected end of input");
        return false;
    }

    start = data_ + pos_;
    pos_ += static_cast<size_t>(len);
    return true;
}

///-----------------------------------------------------------------------------
///
std::optional<value> decoder::item
(
    size_t depth        ///< current nesting depth
)
{
    if ( depth > limits_.max_depth )
        return fail("cbor: nesting deeper than the limit");

    if ( ++count_ > limits_.max_total_items )
        return fail("cbor: more values than the limit");

    uint8_t major = 0, info = 0;
    uint64_t arg = 0;

    if ( !head(major, info, arg) )
        return std::nullopt;

    constexpr uint64_t INT_MAX64 = static_cast<uint64_t>(std::numeric_limits<int64_t>::max());

    switch ( major )
    {
        case MAJOR_UNSIGNED:
            if ( arg > INT_MAX64 )
                return fail("cbor: integer out of range");
            return value(static_cast<int64_t>(arg));

        case MAJOR_NEGATIVE:
            if ( arg > INT_MAX64 )
                return fail("cbor: integer out of range");
            return value(-1 - static_cast<int64_t>(arg));

        case MAJOR_BYTES:
        {
            const uint8_t *start = nullptr;
            if ( !body(arg, start) ) return std::nullopt;
            return value(value::bytes_t(start, start + arg));
        }

        case MAJOR_TEXT:
        {
            const uint8_t *start = nullptr;
            if ( !body(arg, start) ) return std::nullopt;

            const char *text = reinterpret_cast<const char*>(start);

            if ( !detail::utf8_valid(text, static_cast<size_t>(arg)) )
                return fail("cbor: invalid UTF-8 in text string");

            return value(std::string(text, static_cast<size_t>(arg)));
        }

        case MAJOR_ARRAY:
        {
            // Every item takes at least one byte, so a count beyond the remaining input is malformed
            if ( arg > limits_.max_items )
                return fail("cbor: array has more items than the limit");
            if ( arg > len_ - pos_ )
                return fail("cbor: unexpected end of input");

            value::array_t items;
            items.reserve(static_cast<size_t>(arg));

            for ( uint64_t k = 0; k < arg; ++k )
            {
                auto element = item(depth + 1);
                if ( !element ) return std::nullopt;
                items.push_back(std::move(*element));
            }

            return value(std::move(items));
        }

        case MAJOR_MAP:
        {
            if ( arg > limits_.max_items )
                return fail("cbor: map has more entries than the limit");
            if ( arg > (len_ - pos_) / 2 )
                return fail("cbor: unexpected end of input");

            value::map_t entries;

            for ( uint64_t k = 0; k < arg; ++k )
            {
                auto key = item(depth + 1);
                if ( !key ) return std::nullopt;

                const std::string *name = key->get_string();
                if ( !name )
                    return fail("cbor: map keys must be text strings");

                auto entry = item(depth + 1);
                if ( !entry ) return std::nullopt;

                if ( !entries.emplace(*name, std::move(*entry)).second )
                    return fail("cbor: duplicate map key");
            }

            return value(std::move(entries));
        }

        case MAJOR_TAG:
            return fail("cbor: tags are not supported");

        case MAJOR_SIMPLE:
        default:
            switch ( info )
            {
                case 20: return value(false);
                case 21: return value(true);
                case 22: return value();

                case 25:                                        // half precision
                {
                    const uint16_t h    = static_cast<uint16_t>(arg);
                    const int      exp  = (h >> 10) & 0x1F;
                    const int      mant = h & 0x3FF;
                    double d;

                    if ( exp == 0 )        d = std::ldexp(mant, -24);
                    else if ( exp == 31 )  d = mant ? std::numeric_limits<double>::quiet_NaN()
                                                    : std::numeric_limits<double>::infinity();
                    else                   d = std::ldexp(mant + 1024, exp - 25);

                    return value( (h & 0x8000) ? -d : d );
                }

                case 26:                                        // single precision
                {
                    const uint32_t u = static_cast<uint32_t>(arg);
                    float f = 0;
                    std::memcpy(&f, &u, sizeof(f));
                    return value(static_cast<double>(f));
                }

                case 27:                                        // double precision
                {
                    double d = 0;
                    std::memcpy(&d, &arg, sizeof(d));
                    return value(d);
                }

                default:
                    return fail("cbor: unsupported simple value");
            }
    }
}

}

///-----------------------------------------------------------------------------
///
void cbor::encode
(
    const value &val,               ///< value to encode
    std::vector<uint8_t> &out       ///< buffer to append to
)
{
    put_value(out, val);
}

///-----------------------------------------------------------------------------
///
std::vector<uint8_t> cbor::encode
(
    const value &val                ///< value to encode
)
{
    std::vector<uint8_t> out;
    put_value(out, val);
    return out;
}

///-----------------------------------------------------------------------------
///
std::optional<value> cbor::decode
(
    const uint8_t *data,            ///< input bytes
    size_t len,                     ///< input length
    const decode_limits &limits,    ///< limits to enforce
    std::string *err                ///< receives an error description on failure (optional)
)
noexcept
{
    try
    {
        if ( len > limits.max_total )
        {
            if ( err ) *err = "cbor: input larger than the limit";
            return std::nullopt;
        }

        decoder dec(data, len, limits);
        auto result = dec.item(0);

        if ( result && !dec.finished() )
        {
            if ( err ) *err = "cbor: trailing bytes after the item";
            return std::nullopt;
        }

        if ( !result && err )
            *err = dec.error();

        return result;
    }
    catch (...)
    {
        if ( err ) *err = "cbor: out of memory";
        return std::nullopt;
    }
}

///-----------------------------------------------------------------------------
///
std::optional<value> cbor::decode
(
    const std::vector<uint8_t> &data,   ///< input bytes
    const decode_limits &limits,        ///< limits to enforce
    std::string *err                    ///< receives an error description on failure (optional)
)
noexcept
{
    return decode(data.data(), data.size(), limits, err);
}
