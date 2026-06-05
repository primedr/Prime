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

#include <functional>
#include <utility>

namespace prime
{

using binding_id         = size_t;      ///< Identifier number associated with any callback binding

///-----------------------------------------------------------------------------
/// @brief Generic wrapper for bound callbacks with optional owner tracking
///
/// @details
/// This class provides a movable, non-copyable wrapper around a callable object
/// with a specified signature. It is used internally by the notification system
/// to manage callbacks and their associated receiver/owner lifetime tracking.
/// The templated signature allows the same class to be reused for different
/// callback types (e.g., notification callbacks and threadpool-style jobs).
///
template
<
    typename Signature  ///< The function signature of the wrapped callable (e.g. `void(const package&)` or `void(prime::any&, const std::atomic<bool>&)`)
>
class handle
{
    public:
    //-------------------------------------------------------------------------

    handle () = default;
    /// @brief Default constructor - creates an empty/invalid handle
    handle ( std::function<Signature> cb, prime::any owner={} );
    /// @brief Move constructor
    handle ( handle&& other ) noexcept;
    /// @brief Copy constructor (deleted)
    handle ( const handle& )            = delete;
    
    /// @brief Move assignment operator
    handle& operator= ( handle&& other ) noexcept;
    // Copy assignment explicitly deleted
    handle& operator= (const handle& ) = delete;

    /// @brief Call operator - forwards arguments to the wrapped callable
    template <typename... Args>
    auto operator() (Args&&... args) const
            -> decltype(std::declval<std::function<Signature>>()(std::forward<Args>(args)...));

    /// @brief Check whether this handle contains a valid callable
    explicit operator bool() const noexcept;

    std::function<Signature> cb_;     ///< The bound callable
    prime::any                 owner_;  ///< Optional owner for lifetime tracking (notification use only)
};

///-----------------------------------------------------------------------------
///
template <typename Signature>
handle<Signature>::handle
(
    std::function<Signature> cb,    ///< The callable to wrap (moved into the handle
    prime::any owner                  ///< Optional owner pointer wrapped in prime::any
)
: cb_(std::move(cb)), owner_(std::move(owner))
{
}

///-----------------------------------------------------------------------------
///
template <typename Signature>
handle<Signature>::handle
(
    handle<Signature>&& other     ///< other handle
)
noexcept
: cb_(std::move(other.cb_)), owner_(std::move(other.owner_))
{
    other.cb_ = nullptr;
}

///-----------------------------------------------------------------------------
///
template <typename Signature>
handle<Signature>& handle<Signature>::operator=
(
    handle<Signature>&& other     ///< other handle
)
noexcept
{
    if (this != &other)
    {
        cb_    = std::move(other.cb_);
        owner_ = std::move(other.owner_);
        other.cb_ = nullptr;
    }
    return *this;
}

///-----------------------------------------------------------------------------
///
/// @return        The result of invoking the callable (if any)
template <typename Signature> template <typename... Args>
auto handle<Signature>::operator()
(
    Args&&... args  ///< Arguments matching the Signature
)
const
-> decltype(std::declval<std::function<Signature>>()(std::forward<Args>(args)...))
{
    if (cb_)
    {
        return cb_(std::forward<Args>(args)...);
    }
    // Policy: do nothing / return default-constructed result if empty
}

///-----------------------------------------------------------------------------
///
/// @return true if cb_ is non-null, false otherwise
///
template <typename Signature>
handle<Signature>::operator bool
()
const
noexcept
{
    return static_cast<bool>(cb_);
}

namespace detail
{

///-----------------------------------------------------------------------------
/// Forward declaration of make_plain_lambda (needed for make_member_like_lambda)
///
template <typename Signature, typename F>
auto make_plain_lambda(F&& f);

///-----------------------------------------------------------------------------
/// Member-like lambda wrapper: captures obj + method, prepends obj on invoke
///
template <typename Signature, typename Method, typename Obj>
auto make_member_like_lambda
(
    Method &&method,    ///< Receiver class method
    Obj     &obj        ///< Receiver object
)
{
    auto wrapped = [&obj, method = std::forward<Method>(method)] (auto&&... args) -> decltype(auto)
    {
        return std::invoke(method, obj, std::forward<decltype(args)>(args)...);
    };
    
    return make_plain_lambda<Signature>(std::move(wrapped));
}

///-----------------------------------------------------------------------------
/// Actual lambda factory: unpacks Signature using pointer-to-function idiom
/// Note: uses deduced template arguments on the impl call (no explicit <Signature>)
///
template <typename R, typename... Args, typename F>
auto make_plain_lambda_impl
(
    F&& f,          ///<
    R(*)(Args...)   ///<
)
{
    return [f = std::forward<F>(f)] (Args... args) mutable -> R
    {
        return std::invoke(f, std::forward<Args>(args)...);
    };
}

///-----------------------------------------------------------------------------
///
template <typename Signature, typename F>
auto make_plain_lambda
(
    F&& f   ///<
)
{
    return make_plain_lambda_impl(std::forward<F>(f), static_cast<Signature*>(nullptr));
}

/// @brief Generic make_handle_impl — selects behavior based on HasObject
template <typename Signature, typename HasObject = std::false_type>
struct make_handle_impl;

///-----------------------------------------------------------------------------
///
template <typename Signature>
struct make_handle_impl<Signature, std::true_type>
{
    template <typename Method, typename Obj>
    static handle<Signature> create(Method&& fn, Obj& obj)
    {
        auto lambda = make_member_like_lambda<Signature>(
            std::forward<Method>(fn), obj);
        prime::any owner = static_cast<const void*>(&obj);
        return handle<Signature>{std::move(lambda), std::move(owner)};
    }
};

///-----------------------------------------------------------------------------
///
template <typename Signature>
struct make_handle_impl<Signature, std::false_type>
{
    template <typename FnPtr>
    static handle<Signature> create(FnPtr fn)
    {
        auto lambda = make_plain_lambda<Signature>(fn);
        return handle<Signature>{std::move(lambda), nullptr};
    }
};

} // namespace detail

}
