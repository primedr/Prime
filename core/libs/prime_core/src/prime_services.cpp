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

#include "prime_services.h"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

using namespace prime;

///-----------------------------------------------------------------------------
///
uint64_t system_timestamper::now_us
()
noexcept
{
    const auto since_epoch = std::chrono::system_clock::now().time_since_epoch();

    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(since_epoch).count());
}

///-----------------------------------------------------------------------------
/// Same format as notification::timestamp(): local time to the millisecond.
///
std::string prime::timestamp_format
(
    uint64_t time_us        ///< microseconds since the Unix epoch
)
{
    const std::time_t seconds = static_cast<std::time_t>(time_us / 1'000'000);
    const unsigned    millis  = static_cast<unsigned>((time_us / 1'000) % 1'000);

    std::tm local{};

#if defined(_WIN32)
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif

    std::ostringstream ts;
    ts << std::put_time(&local, "%Y-%m-%d %H:%M:%S")
       << "." << std::setfill('0') << std::setw(3) << millis;

    return ts.str();
}

///-----------------------------------------------------------------------------
///
bool transport_settings::valid
()
const noexcept
{
    return queue_size > 0
        && limits.max_depth > 0 && limits.max_string > 0 && limits.max_items > 0 && limits.max_total > 0
        && discovery_window_us > 0
        && heartbeat_us > 0
        && peer_timeout_us > heartbeat_us
        && sync_timeout_us > 0
        && dedupe_us > 0;
}

///-----------------------------------------------------------------------------
///
void detail::transport_access::attach
(
    transport &trans,                           ///< transport to connect
    std::shared_ptr<transport_sink> sink        ///< sink to receive its reports
)
{
    std::lock_guard<std::mutex> lock(trans.sink_mutex_);
    trans.sink_ = std::move(sink);
}

///-----------------------------------------------------------------------------
///
void detail::transport_access::detach
(
    transport &trans                            ///< transport to disconnect
)
{
    std::lock_guard<std::mutex> lock(trans.sink_mutex_);
    trans.sink_.reset();
}

///-----------------------------------------------------------------------------
///
bool detail::transport_access::attached
(
    const transport &trans                      ///< transport to check
)
{
    std::lock_guard<std::mutex> lock(trans.sink_mutex_);
    return static_cast<bool>(trans.sink_);
}

///-----------------------------------------------------------------------------
///
transport::~transport
()
{
    std::lock_guard<std::mutex> lock(sink_mutex_);
    sink_.reset();
}

///-----------------------------------------------------------------------------
///
transport_settings& transport::settings
()
noexcept
{
    return settings_;
}

///-----------------------------------------------------------------------------
///
const transport_settings& transport::settings
()
const noexcept
{
    return settings_;
}

///-----------------------------------------------------------------------------
///
void transport::authenticator
(
    std::shared_ptr<prime::authenticator> auth  ///< authenticator to attach, or nullptr for none
)
noexcept
{
    auth_ = std::move(auth);
}

///-----------------------------------------------------------------------------
///
std::shared_ptr<prime::authenticator> transport::authenticator
()
const noexcept
{
    return auth_;
}

///-----------------------------------------------------------------------------
///
bool transport::ordered
()
const noexcept
{
    return true;
}

///-----------------------------------------------------------------------------
///
std::shared_ptr<detail::transport_sink> transport::sink
()
const noexcept
{
    std::lock_guard<std::mutex> lock(sink_mutex_);
    return sink_;
}

///-----------------------------------------------------------------------------
///
void transport::opened
()
noexcept
{
    if ( auto target = sink() )
        target->transport_opened();
}

///-----------------------------------------------------------------------------
///
void transport::closed
()
noexcept
{
    if ( auto target = sink() )
        target->transport_closed();
}

///-----------------------------------------------------------------------------
///
void transport::received
(
    const uint8_t *data,        ///< frame bytes
    size_t len                  ///< frame length
)
noexcept
{
    if ( auto target = sink() )
        target->transport_received(data, len);
}

///-----------------------------------------------------------------------------
///
void transport::error
(
    int code,                   ///< transport-defined error code
    const std::string &what     ///< description
)
noexcept
{
    if ( auto target = sink() )
        target->transport_error(code, what);
}
