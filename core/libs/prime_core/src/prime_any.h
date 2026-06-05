/// @copyright Copyright 2026 Stephen McCauley
///
/// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
/// documentation files (the "Software"), to deal in the Software without restriction, including without limitation
/// the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
/// to permit persons to whom the Software is furnished to do so, subject to the following conditions:
///
/// The above copyright notice and this permission notice shall be included in all copies or substantial portions
/// of the Software.
///
/// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
/// INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
/// PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
/// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
/// AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
/// WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#pragma once

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief RTTI-independent type token.
///
/// @details A compile-time stable 64-bit identifier for a type, derived by
/// hashing the compiler-generated function signature string. Unlike
/// std::type_index, this value is identical across shared library boundaries
/// within the same build because it depends only on the string literal produced
/// by the compiler for a given type — not on a runtime-allocated type_info
/// object whose address varies between runtime instances.
///
using type_token = uint64_t;

namespace detail
{

///-----------------------------------------------------------------------------
/// @brief FNV-1a 64-bit compile-time string hash.
///
/// @details Produces a stable hash of a null-terminated string at compile time.
/// Used internally to derive type tokens from compiler-generated function
/// signature strings.
///
constexpr uint64_t fnv1a
(
    const char* s,                              ///< null-terminated string to hash
    uint64_t    hash = 14695981039346656037ULL  ///< FNV offset basis
)
{
    return *s ? fnv1a(s + 1, (hash ^ static_cast<uint8_t>(*s)) * 1099511628211ULL) : hash;
}

///-----------------------------------------------------------------------------
/// @brief Derive a type_token for the given type T.
///
/// @details Hashes the compiler-generated function signature, which encodes T
/// by name. The result is constexpr and identical in every translation unit
/// and shared library compiled from the same source in the same build.
/// It is not stable across compiler versions or different builds.
///
template <typename T>
constexpr type_token token_for
()
{
    return fnv1a(
#if defined(_MSC_VER)
        __FUNCSIG__
#else
        __PRETTY_FUNCTION__
#endif
    );
}

} // namespace detail


///-----------------------------------------------------------------------------
/// @brief Exception thrown when an any_cast fails due to a type mismatch.
///
/// @details Drop-in replacement for std::bad_any_cast. Thrown by
/// prime::any_cast when the requested type does not match the stored type.
///
class bad_any_cast : public std::bad_cast
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Returns a descriptive error message.
    const char* what () const noexcept override
    {
        return "prime::bad_any_cast: type mismatch";
    }
};


///-----------------------------------------------------------------------------
/// @brief RTTI-independent, type-erased value container.
///
/// @details A drop-in replacement for std::any that does not depend on
/// std::type_info or RTTI for type identification. Instead it uses a
/// compile-time type_token (a hash of the type name) which is stable across
/// shared library boundaries within a single build.
///
/// The interface mirrors std::any closely: has_value(), reset(), type_token(),
/// and the free function any_cast<T>(). The key behavioural differences from
/// std::any are:
///
///   - Type identification uses prime::type_token rather than std::type_info.
///     The type() method returns a type_token, not a std::type_index.
///   - No small-buffer optimisation: the value is always heap-allocated via
///     std::shared_ptr<void>, ensuring safe ownership transfer across shared
///     library boundaries when using separate static runtimes.
///   - prime::bad_any_cast is thrown on type mismatch rather than
///     std::bad_any_cast, allowing catch clauses to work correctly across
///     shared library boundaries.
///
class any
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Default constructor — constructs an empty any.
    any () = default;

    /// @brief Destructor.
    ~any () = default;

    /// @brief Copy constructor.
    any ( const any& other ) = default;

    /// @brief Move constructor.
    any ( any&& other ) noexcept = default;

    /// @brief Constructs an any holding a copy or move of the given value.
    template <
        typename T,
        typename = std::enable_if_t<!std::is_same_v<std::decay_t<T>, any>>
    >
    any ( T&& value );

    /// @brief Copy assignment.
    any& operator= ( const any& other ) = default;

    /// @brief Move assignment.
    any& operator= ( any&& other ) noexcept = default;

    /// @brief Assigns a new value, replacing any currently held value.
    template <
        typename T,
        typename = std::enable_if_t<!std::is_same_v<std::decay_t<T>, any>>
    >
    any& operator= ( T&& value );

    /// @brief Returns true if this any holds a value.
    bool has_value () const noexcept;

    /// @brief Destroys the contained value. After this call has_value() returns false.
    void reset () noexcept;

    /// @brief Returns the type_token of the contained type, or 0 if empty.
    prime::type_token type () const noexcept;

    private:
    //-------------------------------------------------------------------------

    prime::type_token       token_  = 0;        ///< type identity token for the stored value
    std::shared_ptr<void>   data_;              ///< heap-allocated storage for the contained value

    /// @brief Provides typed access to the stored value. Used by any_cast.
    template <typename T>
    friend const T& any_cast ( const any& operand );

    /// @brief Provides typed access to the stored value. Used by any_cast.
    template <typename T>
    friend T& any_cast ( any& operand );

    /// @brief Provides pointer-based access to the stored value. Used by any_cast.
    template <typename T>
    friend const T* any_cast ( const any* operand ) noexcept;

    /// @brief Provides pointer-based access to the stored value. Used by any_cast.
    template <typename T>
    friend T* any_cast ( any* operand ) noexcept;
};


///-----------------------------------------------------------------------------
/// @brief Casts a const any reference to the requested type.
///
/// @details Throws prime::bad_any_cast if the any is empty or the stored type
/// does not match T.
///
template <typename T>
inline const T& any_cast
(
    const any& operand  ///< the any object to cast
)
{
    if (!operand.data_ || operand.token_ != detail::token_for<std::decay_t<T>>())
        throw bad_any_cast{};

    return *reinterpret_cast<const std::decay_t<T>*>(operand.data_.get());
}

///-----------------------------------------------------------------------------
/// @brief Casts a mutable any reference to the requested type.
///
/// @details Throws prime::bad_any_cast if the any is empty or the stored type
/// does not match T.
///
template <typename T>
inline T& any_cast
(
    any& operand    ///< the any object to cast
)
{
    if (!operand.data_ || operand.token_ != detail::token_for<std::decay_t<T>>())
        throw bad_any_cast{};

    return *reinterpret_cast<std::decay_t<T>*>(operand.data_.get());
}

///-----------------------------------------------------------------------------
/// @brief Pointer-based cast — returns nullptr if the any is empty or the type
/// does not match. Never throws.
///
template <typename T>
inline const T* any_cast
(
    const any* operand  ///< pointer to the any object to cast (may be null)
)
noexcept
{
    if (!operand || !operand->data_ || operand->token_ != detail::token_for<std::decay_t<T>>())
        return nullptr;

    return reinterpret_cast<const std::decay_t<T>*>(operand->data_.get());
}

///-----------------------------------------------------------------------------
/// @brief Pointer-based cast — returns nullptr if the any is empty or the type
/// does not match. Never throws.
///
template <typename T>
inline T* any_cast
(
    any* operand    ///< pointer to the any object to cast (may be null)
)
noexcept
{
    if (!operand || !operand->data_ || operand->token_ != detail::token_for<std::decay_t<T>>())
        return nullptr;

    return reinterpret_cast<std::decay_t<T>*>(operand->data_.get());
}


///-----------------------------------------------------------------------------
///
template <typename T, typename>
inline any::any
(
    T&& value   ///< value to store
)
: token_( detail::token_for<std::decay_t<T>>() )
, data_ ( std::make_shared<std::decay_t<T>>(std::forward<T>(value)) )
{
}

///-----------------------------------------------------------------------------
///
template <typename T, typename>
inline any& any::operator=
(
    T&& value   ///< value to store
)
{
    token_ = detail::token_for<std::decay_t<T>>();
    data_  = std::make_shared<std::decay_t<T>>(std::forward<T>(value));
    return *this;
}

///-----------------------------------------------------------------------------
///
inline bool any::has_value
()
const
noexcept
{
    return data_ != nullptr;
}

///-----------------------------------------------------------------------------
///
inline void any::reset
()
noexcept
{
    token_ = 0;
    data_.reset();
}

///-----------------------------------------------------------------------------
///
inline prime::type_token any::type
()
const
noexcept
{
    return token_;
}

} // namespace prime
