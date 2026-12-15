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


///-----------------------------------------------------------------------------
///
template <typename T>
inline std::function<bool(const prime::any&, value&)> codec_registry::make_encoder
(
    std::function<value(const T&)> encode   ///< type-specific encoder
)
{
    return [encode = std::move(encode)] (const prime::any &payload, value &out) -> bool
    {
        const T *typed = prime::any_cast<T>(&payload);

        if ( !typed )
            return false;

        try
        {
            out = encode(*typed);
            return true;
        }
        catch (...)
        {
            return false;
        }
    };
}

///-----------------------------------------------------------------------------
///
template <typename T>
inline bool codec_registry::add
(
    const std::string &wire_name,                                   ///< stable wire name for T
    uint32_t version,                                               ///< codec version
    std::function<value(const T&)> encode,                          ///< T to value
    std::function<std::optional<T>(const value&, uint32_t)> decode  ///< value to T, or nothing if invalid
)
{
    if ( wire_name.empty() || !encode || !decode )
        return false;

    auto entry = std::make_unique<codec>();
    entry->wire_name = wire_name;
    entry->version   = version;
    entry->token     = detail::token_for<T>();
    entry->encode    = make_encoder<T>(std::move(encode));
    entry->decode    = [decode = std::move(decode)] (const value &in, uint32_t ver, prime::any &payload) -> bool
    {
        try
        {
            std::optional<T> typed = decode(in, ver);

            if ( !typed )
                return false;

            payload = std::move(*typed);
            return true;
        }
        catch (...)
        {
            return false;
        }
    };

    return insert(std::move(entry));
}

///-----------------------------------------------------------------------------
/// Integers travel by width and sign: "prime.int8" … "prime.uint64". Unsigned
/// 64-bit values above INT64_MAX are sent as 8 big-endian bytes.
///
template <typename T>
inline void codec_registry::add_integer
()
{
    static_assert(std::is_integral_v<T> && !std::is_same_v<T, bool>, "integer types only");

    const std::string wire_name = std::string(std::is_signed_v<T> ? "prime.int" : "prime.uint")
                                + std::to_string(sizeof(T) * 8);

    auto encode = [](const T &v) -> value
    {
        if constexpr ( std::is_unsigned_v<T> && sizeof(T) == 8 )
        {
            if ( v > static_cast<T>(std::numeric_limits<int64_t>::max()) )
            {
                value::bytes_t be(8);
                for ( int k = 0; k < 8; ++k ) be[k] = static_cast<uint8_t>(v >> (56 - 8 * k));
                return value(std::move(be));
            }
        }

        return value(static_cast<int64_t>(v));
    };

    auto decode = [](const value &in, uint32_t) -> std::optional<T>
    {
        if ( const value::bytes_t *be = in.get_bytes() )
        {
            if constexpr ( std::is_unsigned_v<T> && sizeof(T) == 8 )
            {
                if ( be->size() != 8 ) return std::nullopt;
                T v = 0;
                for ( uint8_t b : *be ) v = (v << 8) | b;
                return v;
            }

            return std::nullopt;
        }

        const auto i = in.get_int();

        if ( !i )
            return std::nullopt;

        if constexpr ( std::is_signed_v<T> )
        {
            if ( *i < std::numeric_limits<T>::min() || *i > std::numeric_limits<T>::max() )
                return std::nullopt;
        }
        else
        {
            if ( *i < 0 || static_cast<uint64_t>(*i) > std::numeric_limits<T>::max() )
                return std::nullopt;
        }

        return static_cast<T>(*i);
    };

    if ( !add<T>(wire_name, 1, encode, decode) )
    {
        // Another C++ type of the same width already owns the name: encode this one under it too
        auto entry = std::make_unique<codec>();
        entry->wire_name = wire_name;
        entry->version   = 1;
        entry->token     = detail::token_for<T>();
        entry->encode    = make_encoder<T>(encode);
        insert_alias(std::move(entry));
    }
}
