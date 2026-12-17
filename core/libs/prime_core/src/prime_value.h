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

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief   Limits applied when decoding untrusted CBOR or JSON input.
///
/// Every decoder checks these before allocating, so malformed or hostile input
/// is rejected without excessive memory use or deep recursion.
///
struct decode_limits
{
    size_t max_depth  = 32;             ///< deepest nesting of arrays and maps
    size_t max_string = 1 << 20;        ///< longest string or byte string, in bytes
    size_t max_items  = 1 << 16;        ///< most entries in one array or map
    size_t max_total  = 16 << 20;       ///< largest whole input, in bytes
    size_t max_total_items = 1 << 20;   ///< most values in the whole input (arrays and maps limit their own entries with max_items)
};

///-----------------------------------------------------------------------------
/// @brief   A self-describing tree value.
///
/// Holds null, a boolean, a 64-bit integer, a double, a string, bytes, an array
/// of values or a map of string keys to values. Map keys are kept sorted, so the
/// same content always encodes to the same bytes. Converts to and from CBOR
/// (prime_cbor.h) and JSON (prime_json.h).
///
class value
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Kinds of content a value can hold
    enum class kind : uint8_t
    {
        NUL     = 0,    ///< no content
        BOOLEAN = 1,    ///< true or false
        INTEGER = 2,    ///< signed 64-bit integer
        REAL    = 3,    ///< double
        STRING  = 4,    ///< UTF-8 text
        BYTES   = 5,    ///< raw bytes
        ARRAY   = 6,    ///< ordered list of values
        MAP     = 7     ///< string keys to values, sorted by key
    };

    using array_t = std::vector<value>;                 ///< array storage type
    using map_t   = std::map<std::string, value>;       ///< map storage type
    using bytes_t = std::vector<uint8_t>;               ///< byte string storage type

    /// @brief Construct a null value
    value () = default;
    /// @brief Construct a boolean value
    value ( bool val );
    /// @brief Construct an integer value (smaller integer types promote to this)
    value ( int val );
    /// @brief Construct an integer value
    value ( long val );
    /// @brief Construct an integer value
    value ( long long val );
    /// @brief Construct an integer value
    value ( unsigned int val );
    /// @brief Construct an integer value – throws std::out_of_range above INT64_MAX
    value ( unsigned long val );
    /// @brief Construct an integer value – throws std::out_of_range above INT64_MAX
    value ( unsigned long long val );
    /// @brief Construct a real value
    value ( double val );
    /// @brief Construct a string value
    value ( std::string val );
    /// @brief Construct a string value
    value ( const char *val );
    /// @brief Construct a byte string value
    value ( bytes_t val );
    /// @brief Construct an array value
    value ( array_t val );
    /// @brief Construct a map value
    value ( map_t val );

    /// @brief Create an empty array value
    static value array ();
    /// @brief Create an empty map value
    static value map ();

    /// @brief Kind of content held
    kind type () const noexcept;

    /// @brief True if the value is null
    bool is_null () const noexcept;
    /// @brief True if the value is a boolean
    bool is_bool () const noexcept;
    /// @brief True if the value is an integer
    bool is_int () const noexcept;
    /// @brief True if the value is a real
    bool is_real () const noexcept;
    /// @brief True if the value is a string
    bool is_string () const noexcept;
    /// @brief True if the value is a byte string
    bool is_bytes () const noexcept;
    /// @brief True if the value is an array
    bool is_array () const noexcept;
    /// @brief True if the value is a map
    bool is_map () const noexcept;

    /// @brief The boolean held – throws std::runtime_error if not a boolean
    bool as_bool () const;
    /// @brief The integer held – throws std::runtime_error if not an integer
    int64_t as_int () const;
    /// @brief The real held, or the integer held converted to double – throws std::runtime_error otherwise
    double as_real () const;
    /// @brief The string held – throws std::runtime_error if not a string
    const std::string& as_string () const;
    /// @brief The bytes held – throws std::runtime_error if not a byte string
    const bytes_t& as_bytes () const;
    /// @brief The array held – throws std::runtime_error if not an array
    const array_t& as_array () const;
    /// @brief The array held, for changing – throws std::runtime_error if not an array
    array_t& as_array ();
    /// @brief The map held – throws std::runtime_error if not a map
    const map_t& as_map () const;
    /// @brief The map held, for changing – throws std::runtime_error if not a map
    map_t& as_map ();

    /// @brief The boolean held, or nothing if not a boolean
    std::optional<bool> get_bool () const noexcept;
    /// @brief The integer held, or nothing if not an integer
    std::optional<int64_t> get_int () const noexcept;
    /// @brief The real held (or integer as double), or nothing otherwise
    std::optional<double> get_real () const noexcept;
    /// @brief Pointer to the string held, or null if not a string
    const std::string* get_string () const noexcept;
    /// @brief Pointer to the bytes held, or null if not a byte string
    const bytes_t* get_bytes () const noexcept;
    /// @brief Pointer to the array held, or null if not an array
    const array_t* get_array () const noexcept;
    /// @brief Pointer to the map held, or null if not a map
    const map_t* get_map () const noexcept;

    /// @brief Find a map entry by key – null if not a map or the key is missing
    const value* find ( const std::string &key ) const noexcept;
    /// @brief Access a map entry, creating it (and turning a null value into a map) if needed
    value& operator[] ( const std::string &key );
    /// @brief Access a map entry, creating it (and turning a null value into a map) if needed
    value& operator[] ( const char *key );
    /// @brief Access an array element – throws std::out_of_range if out of range or not an array
    value& operator[] ( size_t index );
    /// @brief Access an array element (so v[0] isn't mistaken for a null key) – throws std::out_of_range if out of range
    value& operator[] ( int index );
    /// @brief Read a map entry – throws std::out_of_range if not a map or the key is missing
    const value& at ( const std::string &key ) const;
    /// @brief Read an array element – throws std::out_of_range if not an array or out of range
    const value& at ( size_t index ) const;
    /// @brief Append to an array, turning a null value into an array if needed
    void push_back ( value val );
    /// @brief Number of entries in an array or map, length of a string or byte string, otherwise 0
    size_t size () const noexcept;

    /// @brief Deep equality – kinds and contents must match
    bool operator== ( const value &other ) const noexcept;
    /// @brief Deep inequality
    bool operator!= ( const value &other ) const noexcept;

    private:
    //-------------------------------------------------------------------------

    using storage = std::variant<std::monostate, bool, int64_t, double, std::string, bytes_t, array_t, map_t>;

    storage data_;      ///< content held, in kind order
};

namespace detail
{

/// @brief True if the bytes are well-formed UTF-8 (no overlong forms, surrogates or values above U+10FFFF)
bool utf8_valid ( const char *text, size_t len ) noexcept;

}

}
