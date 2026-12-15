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

#include "prime_codec.h"

#include <cstdint>
#include <mutex>

using namespace prime;

///-----------------------------------------------------------------------------
///
codec_registry& codec_registry::instance
()
{
    static codec_registry registry;
    return registry;
}

///-----------------------------------------------------------------------------
///
codec_registry::codec_registry
()
{
    add<bool>("prime.bool", 1,
        [](const bool &v) { return value(v); },
        [](const value &in, uint32_t) { return in.get_bool(); });

    add_integer<int8_t>();
    add_integer<int16_t>();
    add_integer<int32_t>();
    add_integer<int64_t>();
    add_integer<uint8_t>();
    add_integer<uint16_t>();
    add_integer<uint32_t>();
    add_integer<uint64_t>();

    // Platform types that may differ from the fixed-width ones encode under the same wire names
    add_integer<long>();
    add_integer<unsigned long>();
    add_integer<long long>();
    add_integer<unsigned long long>();

    add<float>("prime.float", 1,
        [](const float &v) { return value(static_cast<double>(v)); },
        [](const value &in, uint32_t) -> std::optional<float>
        {
            const auto d = in.get_real();
            if ( !d ) return std::nullopt;
            return static_cast<float>(*d);
        });

    add<double>("prime.double", 1,
        [](const double &v) { return value(v); },
        [](const value &in, uint32_t) { return in.get_real(); });

    add<std::string>("prime.string", 1,
        [](const std::string &v) { return value(v); },
        [](const value &in, uint32_t) -> std::optional<std::string>
        {
            const std::string *s = in.get_string();
            if ( !s ) return std::nullopt;
            return *s;
        });

    add<value::bytes_t>("prime.bytes", 1,
        [](const value::bytes_t &v) { return value(v); },
        [](const value &in, uint32_t) -> std::optional<value::bytes_t>
        {
            const value::bytes_t *b = in.get_bytes();
            if ( !b ) return std::nullopt;
            return *b;
        });

    add<value>("prime.value", 1,
        [](const value &v) { return v; },
        [](const value &in, uint32_t) -> std::optional<value> { return in; });
}

///-----------------------------------------------------------------------------
///
bool codec_registry::insert
(
    std::unique_ptr<codec> entry    ///< codec to store
)
{
    std::unique_lock<std::shared_mutex> lock(mutex_);

    if ( by_token_.count(entry->token) || by_name_.count(entry->wire_name) )
        return false;

    by_token_[entry->token]    = entry.get();
    by_name_[entry->wire_name] = entry.get();
    codecs_.push_back(std::move(entry));
    return true;
}

///-----------------------------------------------------------------------------
///
bool codec_registry::insert_alias
(
    std::unique_ptr<codec> entry    ///< encode-only codec to store
)
{
    std::unique_lock<std::shared_mutex> lock(mutex_);

    if ( by_token_.count(entry->token) )
        return false;

    by_token_[entry->token] = entry.get();
    codecs_.push_back(std::move(entry));
    return true;
}

///-----------------------------------------------------------------------------
///
const codec* codec_registry::find
(
    type_token token                ///< type token of a payload
)
const noexcept
{
    std::shared_lock<std::shared_mutex> lock(mutex_);

    auto itr = by_token_.find(token);
    return ( itr != by_token_.end() ) ? itr->second : nullptr;
}

///-----------------------------------------------------------------------------
///
const codec* codec_registry::find
(
    const std::string &wire_name    ///< wire name from a received payload
)
const noexcept
{
    std::shared_lock<std::shared_mutex> lock(mutex_);

    auto itr = by_name_.find(wire_name);
    return ( itr != by_name_.end() ) ? itr->second : nullptr;
}
