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

#include <string>
#include <list>
#include <utility>
#include <typeindex>

namespace prime
{

///-----------------------------------------------------------------------------
/// Notification delivery method. A sender can use either syncronous or asyncronous methods to delivery a
/// notification. The sender can also specify the type of method to utilize if a response is expected from the
/// receiver.
///
enum class delivery
{
    FORWARD,    ///< Synchronous delivery (direct call to receivers)
    DISPATCH    ///< Asynchronous delivery (queued and processed later)
};

///-----------------------------------------------------------------------------
/// Common header for all notification packages. Contains metadata about the notification.
///
struct pkg_header
{
    /// @brief Default constructor for empty notifications
    pkg_header() = default;
    /// @brief Constructor typically used when creating a new package
    pkg_header ( const std::string& ts, delivery org, delivery dst, std::string top = {}, std::string car = {}, size_t p_size=0);
    /// @brief Constructor with explicit empty flag and type
    pkg_header ( bool emp, const std::string& ts, delivery org, delivery dst, std::type_index type, std::string top={}, std::string car={}, size_t p_size=0 );

    std::type_index type_ = typeid(void);   ///< type of the payload (void if empty)
    bool empty = true;                      ///< true if no payload
    delivery orig_del;                      ///< original delivery mechanism
    delivery dest_del;                      ///< destination delivery mechanism
    std::string timestamp;                  ///< when the notification was sent
    std::string topic;                      ///< topic of the notification
    std::string carrier;                    ///< carrier of the notification
    size_t packet_size = 0;                 ///< size of the packet (for logging or stats)
};

///-----------------------------------------------------------------------------
/// Wrapper for a notification package with type-safe payload access.
///
class package
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Default constructor (empty package)
    package() = default;
    /// @brief Destructor
    ~package() = default;

    /// @brief Construct an empty package with header
    explicit package ( pkg_header hdr );
    /// @brief Construct with typed content and header
    template <typename Tcnt>
    explicit package ( pkg_header hdr, Tcnt&& content );

    /// @brief Access the header part (always safe)
    const pkg_header& header() const;
    /// @brief Access typed content – throws if wrong type or empty
    template <typename Tcnt>
    const Tcnt& content() const;
    
    /// @brief Check whether this package carries any payload
    bool is_empty () const;

    private:
    //-------------------------------------------------------------------------

    pkg_header header_;     ///< metadata header
    prime::any   payload_;    ///< type-erased payload (empty if no value)
};

using package_pair = std::pair<std::string, package>;   ///< Pair used in queues and history: topic + full package
using package_list = std::list<package>;                ///< History storage type for each topic

///-----------------------------------------------------------------------------
///
inline pkg_header::pkg_header
(
    const std::string& ts,  ///<
    delivery org,           ///<
    delivery dst,           ///<
    std::string top,        ///<
    std::string car,        ///<
    size_t p_size           ///<
)
: empty(true), orig_del(org), dest_del(dst), timestamp(ts), topic(std::move(top)), carrier(std::move(car)), packet_size(p_size)
{}

///-----------------------------------------------------------------------------
///
inline pkg_header::pkg_header
(
    bool emp,               ///<
    const std::string& ts,  ///<
    delivery org,           ///<
    delivery dst,           ///<
    std::type_index type,   ///<
    std::string top,        ///<
    std::string car,        ///<
    size_t p_size           ///<
)
: type_(type), empty(emp), orig_del(org), dest_del(dst), timestamp(ts), topic(std::move(top)), carrier(std::move(car)), packet_size(p_size)
{}

///-----------------------------------------------------------------------------
///
inline package::package
(
    pkg_header hdr          ///< the header structure
)
: header_(std::move(hdr)) {}

///-----------------------------------------------------------------------------
///
template <typename Tcnt>
inline package::package
(
    pkg_header hdr,         ///< the header metadata
    Tcnt&& content          ///< the payload value
)
: header_(std::move(hdr)), payload_(std::forward<Tcnt>(content))
{
    header_.empty = false;
    header_.type_ = typeid(Tcnt);
    header_.packet_size = sizeof(Tcnt);  // or use prime::any-specific size if needed
}

///-----------------------------------------------------------------------------
///
inline const pkg_header& package::header
()
const
{
    return header_;
}

///-----------------------------------------------------------------------------
///
template <typename Tcnt>
inline const Tcnt& package::content
()
const
{
    if (!payload_.has_value())
        throw std::runtime_error("Cannot access content: package is empty");
    
    try
    {
        return prime::any_cast<const Tcnt&>(payload_);
    }
    catch (const prime::bad_any_cast&)
    {
        throw std::runtime_error("Requested content type does not match actual payload type");
    }
}

///-----------------------------------------------------------------------------
///
inline bool package::is_empty
()
const
{
    return !payload_.has_value();
}


}

