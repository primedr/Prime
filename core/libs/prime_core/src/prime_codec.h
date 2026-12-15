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

#include "prime_any.h"
#include "prime_value.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <type_traits>
#include <vector>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief   How one payload type is turned into a prime::value and back.
///
/// The wire name identifies the type between builds and machines, because a
/// prime::type_token differs between compilers and builds.
///
struct codec
{
    std::string wire_name;      ///< stable name sent with every payload of this type
    uint32_t    version = 1;    ///< codec version, passed to decode so older payloads can be read
    type_token  token   = 0;    ///< type token of the C++ type this codec encodes

    std::function<bool(const prime::any &payload, value &out)>                  encode;    ///< payload to value
    std::function<bool(const value &in, uint32_t version, prime::any &payload)> decode;    ///< value to payload (may be empty for encode-only aliases)
};

///-----------------------------------------------------------------------------
/// @brief   Registry of payload codecs, shared by the whole process.
///
/// Built-in codecs cover bool, the fixed-width integers, float, double,
/// std::string, std::vector<uint8_t> and prime::value. Applications add their
/// own types with add(). Lookups are thread-safe.
///
/// Integers are identified on the wire by width and sign. Where a platform has
/// two C++ types of the same width (for example long and long long), both
/// encode under the same wire name and are received as the fixed-width type.
///
class codec_registry
{
    // @brief Not allowed to copy this object.
    codec_registry ( const codec_registry& ) = delete;
    // @brief Not allowed to copy this object.
    codec_registry& operator= ( const codec_registry& ) = delete;

    public:
    //-------------------------------------------------------------------------

    /// @brief The process-wide registry
    static codec_registry& instance ();

    /// @brief Add a codec for type T; false if T or the wire name is already registered
    template <typename T>
    bool add ( const std::string &wire_name, uint32_t version,
               std::function<value(const T&)> encode,
               std::function<std::optional<T>(const value&, uint32_t)> decode );

    /// @brief Codec that encodes the given type, or null
    const codec* find ( type_token token ) const noexcept;
    /// @brief Codec that decodes the given wire name, or null
    const codec* find ( const std::string &wire_name ) const noexcept;

    private:
    //-------------------------------------------------------------------------

    /// @brief Constructor – registers the built-in codecs
    codec_registry ();

    /// @brief Store a codec; false if its token or wire name is taken
    bool insert ( std::unique_ptr<codec> entry );
    /// @brief Store an encode-only codec for a type that shares an existing wire name
    bool insert_alias ( std::unique_ptr<codec> entry );
    /// @brief Build the encode function for type T
    template <typename T>
    static std::function<bool(const prime::any&, value&)> make_encoder ( std::function<value(const T&)> encode );
    /// @brief Register an integer type under its width's wire name, or as an alias if the name is taken
    template <typename T>
    void add_integer ();

    mutable std::shared_mutex                       mutex_;     ///< protects the maps
    std::map<type_token, const codec*>              by_token_;  ///< encode lookup
    std::map<std::string, const codec*>             by_name_;   ///< decode lookup
    std::vector<std::unique_ptr<codec>>             codecs_;    ///< owns every codec (never removed)
};

#include "prime_codec.hpp"

}
