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

#include "prime_value.h"

#include <limits>
#include <stdexcept>

using namespace prime;

namespace
{

///-----------------------------------------------------------------------------
/// Convert an unsigned value to the signed storage, rejecting values that don't fit.
///
int64_t checked_signed
(
    unsigned long long val  ///< value to convert
)
{
    if ( val > static_cast<unsigned long long>(std::numeric_limits<int64_t>::max()) )
    {
        throw std::out_of_range("prime::value: integer above INT64_MAX");
    }

    return static_cast<int64_t>(val);
}

}

///-----------------------------------------------------------------------------
///
value::value
(
    bool val   ///< boolean to hold
)
: data_(val)
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    int val   ///< integer to hold
)
: data_(static_cast<int64_t>(val))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    long val   ///< integer to hold
)
: data_(static_cast<int64_t>(val))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    long long val   ///< integer to hold
)
: data_(static_cast<int64_t>(val))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    unsigned int val   ///< integer to hold
)
: data_(static_cast<int64_t>(val))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    unsigned long val   ///< integer to hold
)
: data_(checked_signed(val))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    unsigned long long val   ///< integer to hold
)
: data_(checked_signed(val))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    double val   ///< real to hold
)
: data_(val)
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    std::string val   ///< string to hold
)
: data_(std::move(val))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    const char * val   ///< string to hold (null is treated as empty)
)
: data_(std::string(val ? val : ""))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    bytes_t val   ///< bytes to hold
)
: data_(std::move(val))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    array_t val   ///< array to hold
)
: data_(std::move(val))
{
}

///-----------------------------------------------------------------------------
///
value::value
(
    map_t val   ///< map to hold
)
: data_(std::move(val))
{
}

///-----------------------------------------------------------------------------
///
value value::array
()
{
    return value(array_t{});
}

///-----------------------------------------------------------------------------
///
value value::map
()
{
    return value(map_t{});
}

///-----------------------------------------------------------------------------
///
value::kind value::type
()
const noexcept
{
    return static_cast<kind>(data_.index());
}

///-----------------------------------------------------------------------------
///
bool value::is_null
()
const noexcept
{
    return data_.index() == 0;
}

///-----------------------------------------------------------------------------
///
bool value::is_bool
()
const noexcept
{
    return data_.index() == 1;
}

///-----------------------------------------------------------------------------
///
bool value::is_int
()
const noexcept
{
    return data_.index() == 2;
}

///-----------------------------------------------------------------------------
///
bool value::is_real
()
const noexcept
{
    return data_.index() == 3;
}

///-----------------------------------------------------------------------------
///
bool value::is_string
()
const noexcept
{
    return data_.index() == 4;
}

///-----------------------------------------------------------------------------
///
bool value::is_bytes
()
const noexcept
{
    return data_.index() == 5;
}

///-----------------------------------------------------------------------------
///
bool value::is_array
()
const noexcept
{
    return data_.index() == 6;
}

///-----------------------------------------------------------------------------
///
bool value::is_map
()
const noexcept
{
    return data_.index() == 7;
}

///-----------------------------------------------------------------------------
///
bool value::as_bool
()
const
{
    if ( !is_bool() )
        throw std::runtime_error("prime::value: not a boolean");

    return std::get<bool>(data_);
}

///-----------------------------------------------------------------------------
///
int64_t value::as_int
()
const
{
    if ( !is_int() )
        throw std::runtime_error("prime::value: not an integer");

    return std::get<int64_t>(data_);
}

///-----------------------------------------------------------------------------
///
double value::as_real
()
const
{
    if ( is_real() )
        return std::get<double>(data_);

    if ( is_int() )
        return static_cast<double>(std::get<int64_t>(data_));

    throw std::runtime_error("prime::value: not a number");
}

///-----------------------------------------------------------------------------
///
const std::string& value::as_string
()
const
{
    if ( !is_string() )
        throw std::runtime_error("prime::value: not a string");

    return std::get<std::string>(data_);
}

///-----------------------------------------------------------------------------
///
const value::bytes_t& value::as_bytes
()
const
{
    if ( !is_bytes() )
        throw std::runtime_error("prime::value: not a byte string");

    return std::get<bytes_t>(data_);
}

///-----------------------------------------------------------------------------
///
const value::array_t& value::as_array
()
const
{
    if ( !is_array() )
        throw std::runtime_error("prime::value: not an array");

    return std::get<array_t>(data_);
}

///-----------------------------------------------------------------------------
///
value::array_t& value::as_array
()
{
    if ( !is_array() )
        throw std::runtime_error("prime::value: not an array");

    return std::get<array_t>(data_);
}

///-----------------------------------------------------------------------------
///
const value::map_t& value::as_map
()
const
{
    if ( !is_map() )
        throw std::runtime_error("prime::value: not a map");

    return std::get<map_t>(data_);
}

///-----------------------------------------------------------------------------
///
value::map_t& value::as_map
()
{
    if ( !is_map() )
        throw std::runtime_error("prime::value: not a map");

    return std::get<map_t>(data_);
}

///-----------------------------------------------------------------------------
///
std::optional<bool> value::get_bool
()
const noexcept
{
    if ( is_bool() )
        return std::get<bool>(data_);

    return std::nullopt;
}

///-----------------------------------------------------------------------------
///
std::optional<int64_t> value::get_int
()
const noexcept
{
    if ( is_int() )
        return std::get<int64_t>(data_);

    return std::nullopt;
}

///-----------------------------------------------------------------------------
///
std::optional<double> value::get_real
()
const noexcept
{
    if ( is_real() )
        return std::get<double>(data_);

    if ( is_int() )
        return static_cast<double>(std::get<int64_t>(data_));

    return std::nullopt;
}

///-----------------------------------------------------------------------------
///
const std::string* value::get_string
()
const noexcept
{
    return std::get_if<std::string>(&data_);
}

///-----------------------------------------------------------------------------
///
const value::bytes_t* value::get_bytes
()
const noexcept
{
    return std::get_if<bytes_t>(&data_);
}

///-----------------------------------------------------------------------------
///
const value::array_t* value::get_array
()
const noexcept
{
    return std::get_if<array_t>(&data_);
}

///-----------------------------------------------------------------------------
///
const value::map_t* value::get_map
()
const noexcept
{
    return std::get_if<map_t>(&data_);
}

///-----------------------------------------------------------------------------
///
const value* value::find
(
    const std::string &key  ///< map key to look up
)
const noexcept
{
    const map_t *mp = get_map();

    if ( !mp )
        return nullptr;

    auto itr = mp->find(key);

    return ( itr != mp->end() ) ? &itr->second : nullptr;
}

///-----------------------------------------------------------------------------
///
value& value::operator[]
(
    const std::string &key  ///< map key to access or create
)
{
    if ( is_null() )
        data_ = map_t{};

    return as_map()[key];
}

///-----------------------------------------------------------------------------
///
value& value::operator[]
(
    const char *key         ///< map key to access or create
)
{
    return (*this)[std::string(key ? key : "")];
}

///-----------------------------------------------------------------------------
///
value& value::operator[]
(
    size_t index            ///< array index
)
{
    return as_array().at(index);
}

///-----------------------------------------------------------------------------
///
value& value::operator[]
(
    int index               ///< array index
)
{
    if ( index < 0 )
        throw std::out_of_range("prime::value: negative array index");

    return as_array().at(static_cast<size_t>(index));
}

///-----------------------------------------------------------------------------
///
const value& value::at
(
    const std::string &key  ///< map key to read
)
const
{
    const value *found = find(key);

    if ( !found )
        throw std::out_of_range("prime::value: no map entry \"" + key + "\"");

    return *found;
}

///-----------------------------------------------------------------------------
///
const value& value::at
(
    size_t index            ///< array index
)
const
{
    const array_t *items = get_array();

    if ( !items || index >= items->size() )
        throw std::out_of_range("prime::value: array index out of range");

    return (*items)[index];
}

///-----------------------------------------------------------------------------
///
void value::push_back
(
    value val               ///< value to append
)
{
    if ( is_null() )
        data_ = array_t{};

    as_array().push_back(std::move(val));
}

///-----------------------------------------------------------------------------
///
size_t value::size
()
const noexcept
{
    switch ( type() )
    {
        case kind::STRING:  return std::get<std::string>(data_).size();
        case kind::BYTES:   return std::get<bytes_t>(data_).size();
        case kind::ARRAY:   return std::get<array_t>(data_).size();
        case kind::MAP:     return std::get<map_t>(data_).size();
        default:            return 0;
    }
}

///-----------------------------------------------------------------------------
///
bool value::operator==
(
    const value &other      ///< value to compare with
)
const noexcept
{
    return data_ == other.data_;
}

///-----------------------------------------------------------------------------
///
bool value::operator!=
(
    const value &other      ///< value to compare with
)
const noexcept
{
    return !(data_ == other.data_);
}

///-----------------------------------------------------------------------------
///
bool prime::detail::utf8_valid
(
    const char *text,       ///< bytes to check
    size_t len              ///< number of bytes
)
noexcept
{
    const auto *p = reinterpret_cast<const unsigned char*>(text);
    size_t i = 0;

    while ( i < len )
    {
        unsigned char c = p[i];

        if ( c < 0x80 )
        {
            ++i;
            continue;
        }

        size_t extra = 0;
        uint32_t cp = 0;

        if ( (c & 0xE0) == 0xC0 )      { extra = 1; cp = c & 0x1F; }
        else if ( (c & 0xF0) == 0xE0 ) { extra = 2; cp = c & 0x0F; }
        else if ( (c & 0xF8) == 0xF0 ) { extra = 3; cp = c & 0x07; }
        else                           { return false; }

        if ( extra > len - i - 1 )
        {
            return false;   // truncated sequence
        }

        for ( size_t k = 1; k <= extra; ++k )
        {
            unsigned char cc = p[i + k];

            if ( (cc & 0xC0) != 0x80 )
                return false;

            cp = (cp << 6) | (cc & 0x3F);
        }

        // Reject overlong forms, UTF-16 surrogates and values beyond Unicode
        if ( (extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800) || (extra == 3 && cp < 0x10000) )
            return false;

        if ( (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF )
            return false;

        i += extra + 1;
    }

    return true;
}
