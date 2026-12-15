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

#include "prime_value.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief   Source of time for notification timestamps and sharing timers.
///
/// Register one with notification::timestamper_register to replace the system
/// clock, for example with a clock synchronised to a server, or a controllable
/// clock in tests. Implementations must be thread-safe, must not throw, and
/// should be cheap, because now_us() is called for every package.
///
class timestamper
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Destructor
    virtual ~timestamper () = default;

    /// @brief Current time in microseconds since the Unix epoch
    virtual uint64_t now_us () noexcept = 0;
};

///-----------------------------------------------------------------------------
/// @brief   The default timestamper: the system clock.
///
class system_timestamper final : public timestamper
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Current system time in microseconds since the Unix epoch
    uint64_t now_us () noexcept override;
};

/// @brief Format microseconds since the Unix epoch as local time "YYYY-MM-DD HH:MM:SS.mmm"
std::string timestamp_format ( uint64_t time_us );

///-----------------------------------------------------------------------------
/// @brief   Proves that frames come from a trusted sender.
///
/// Attach one to a transport with transport::authenticator(). Prime then signs
/// every outgoing frame with sign() and checks every incoming frame with
/// verify(), dropping frames that fail. Both are called from Prime's sharing
/// thread only, must not throw, and must always produce code_size() bytes.
///
class authenticator
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Destructor
    virtual ~authenticator () = default;

    /// @brief Number of code bytes appended to every frame
    virtual size_t code_size () const noexcept = 0;
    /// @brief Write code_size() bytes for the frame into code; return false to refuse sending it
    virtual bool sign ( const uint8_t *frame, size_t len, uint8_t *code ) noexcept = 0;
    /// @brief True if code is valid for the frame
    virtual bool verify ( const uint8_t *frame, size_t len, const uint8_t *code ) noexcept = 0;
};

/// @brief Encoding used for frames sent over a transport
enum class frame_encoding : uint8_t
{
    CBOR = 1,   ///< compact binary (default)
    JSON = 2    ///< human-readable text
};

///-----------------------------------------------------------------------------
/// @brief   Sharing settings carried by a transport.
///
/// Prime reads these when the transport is registered. Change them before
/// calling notification::transport_register; later changes have no effect
/// until the transport is registered again.
///
struct transport_settings
{
    std::string     node_id;                            ///< this node's id; empty means a random id each time sharing starts
    frame_encoding  encoding            = frame_encoding::CBOR;  ///< encoding for frames this node sends
    size_t          queue_size          = 10'000;       ///< capacity of each sharing queue (inbound, outbound, offline)
    decode_limits   limits;                             ///< limits applied to every incoming frame
    uint64_t        discovery_window_us = 2'000'000;    ///< initial discovery phase; discovery continues afterwards
    uint64_t        heartbeat_us        = 1'000'000;    ///< interval between heartbeats
    uint64_t        peer_timeout_us     = 5'000'000;    ///< a peer not heard from for this long is dropped
    uint64_t        sync_timeout_us     = 5'000'000;    ///< time to wait for a synchronisation reply before asking the next peer
    uint64_t        dedupe_us           = 600'000'000;  ///< how long seen package ids are remembered to drop duplicates

    /// @brief True if the settings can be used (non-zero sizes and timings, peer timeout longer than the heartbeat)
    bool valid () const noexcept;
};

class transport;

namespace detail
{

///-----------------------------------------------------------------------------
/// @brief   Receives what a transport reports. Implemented inside Prime.
///
/// Calls may arrive from any thread, and may still arrive briefly after the
/// sink has been detached, so implementations must check their own state.
///
class transport_sink
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Destructor
    virtual ~transport_sink () = default;

    /// @brief The transport's network is up
    virtual void transport_opened () noexcept = 0;
    /// @brief The transport's network is down
    virtual void transport_closed () noexcept = 0;
    /// @brief One whole frame arrived
    virtual void transport_received ( const uint8_t *data, size_t len ) noexcept = 0;
    /// @brief The transport reported an error
    virtual void transport_error ( int code, const std::string &what ) noexcept = 0;
};

///-----------------------------------------------------------------------------
/// @brief   Prime's access to a transport's sink. Not for application use.
///
struct transport_access
{
    /// @brief Connect a transport to a sink
    static void attach ( transport &trans, std::shared_ptr<transport_sink> sink );
    /// @brief Disconnect a transport from its sink; later reports are ignored
    static void detach ( transport &trans );
    /// @brief True if the transport is connected to a sink
    static bool attached ( const transport &trans );
};

}

///-----------------------------------------------------------------------------
/// @brief   The application's network connection, as seen by Prime.
///
/// Derive from this class to connect Prime to any network: a socket, a
/// WebSocket, a relay, a broadcast channel. The derived class does all the
/// networking (connecting, addresses, reconnecting, encryption). Prime only
/// hands it whole frames to send, and is told what happens through the
/// protected calls opened(), closed(), received() and error(), which may be
/// made from any thread.
///
/// Register an instance with notification::transport_register to start
/// sharing. The transport also carries the sharing settings and, optionally,
/// an authenticator.
///
class transport
{
    friend struct detail::transport_access;

    // @brief Not allowed to copy this object.
    transport ( const transport& ) = delete;
    // @brief Not allowed to copy this object.
    transport& operator= ( const transport& ) = delete;

    public:
    //-------------------------------------------------------------------------

    /// @brief Constructor
    transport () = default;
    /// @brief Destructor – detaches from Prime, so no further reports are delivered
    virtual ~transport ();

    /// @brief Sharing settings, read when the transport is registered
    transport_settings& settings () noexcept;
    /// @brief Sharing settings, read when the transport is registered
    const transport_settings& settings () const noexcept;

    /// @brief Attach an authenticator (or nullptr for none), before registering the transport
    void authenticator ( std::shared_ptr<prime::authenticator> auth ) noexcept;
    /// @brief The attached authenticator, or nullptr
    std::shared_ptr<prime::authenticator> authenticator () const noexcept;

    /// @brief Send one whole frame to the network; must not block. Return false if it couldn't be accepted.
    virtual bool send ( const uint8_t *data, size_t len ) noexcept = 0;
    /// @brief Largest frame, in bytes, that send() accepts
    virtual size_t max_frame_size () const noexcept = 0;
    /// @brief True if frames are encrypted on the wire (reported in events only)
    virtual bool encrypted () const noexcept = 0;
    /// @brief True if frames from one sender arrive whole and in the order sent
    virtual bool ordered () const noexcept;

    protected:
    //-------------------------------------------------------------------------

    /// @brief Report that the network is up; Prime starts discovery and sends queued packages
    void opened () noexcept;
    /// @brief Report that the network is down; Prime queues shared packages until it reopens
    void closed () noexcept;
    /// @brief Hand Prime one whole frame that arrived from the network
    void received ( const uint8_t *data, size_t len ) noexcept;
    /// @brief Report a transport error; Prime publishes it as an event
    void error ( int code, const std::string &what ) noexcept;

    private:
    //-------------------------------------------------------------------------

    /// @brief Current sink, copied under the lock
    std::shared_ptr<detail::transport_sink> sink () const noexcept;

    transport_settings                      settings_;      ///< sharing settings
    std::shared_ptr<prime::authenticator>   auth_;          ///< optional authenticator
    std::shared_ptr<detail::transport_sink> sink_;          ///< where reports go, set while registered
    mutable std::mutex                      sink_mutex_;    ///< protects sink_
};

}
