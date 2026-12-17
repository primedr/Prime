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
/// Attach one to a remote transport with remote_transport::authenticator(). Prime then signs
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
/// @brief   Sharing settings carried by a remote transport.
///
/// Carried by a remote transport (remote_transport::settings()). Prime reads them
/// when the transport is registered. Change them before calling
/// notification::transport_register; later changes have no effect until the
/// transport is registered again.
///
struct transport_settings
{
    std::string     node_id;                            ///< this node's id: a stable device id, unique per store; empty means a random id each time sharing starts
    bool            source              = false;        ///< this store is the session's source of truth: other stores synchronise from it first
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

}
