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

#include "prime_package.h"
#include "prime_services.h"
#include "prime_transport.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace prime
{

namespace detail
{
    class network_engine;
}

///-----------------------------------------------------------------------------
/// @brief   Another store found by the start-up protocol.
///
struct peer_info
{
    std::string node;               ///< the peer's node id
    uint64_t    start_us      = 0;  ///< when the peer started sharing
    uint64_t    last_heard_us = 0;  ///< when the peer was last heard from
    bool        source        = false;  ///< the peer announced itself as the session's source of truth
};

///-----------------------------------------------------------------------------
/// @brief   A transport that delivers locally and shares with other stores.
///
/// Packages on carriers registered as shared are delivered locally, exactly as
/// local_transport does, and also sent to the network; packages arriving from
/// other stores are delivered into the matching shared carriers.
///
/// Prime never sets up networking. Derive from this class and implement send(),
/// max_frame_size() and encrypted() with the application's own networking
/// (sockets, WebSocket, a relay, broadcast…). Report what happens with the
/// protected calls opened(), closed(), received() and error(), from any thread.
/// Register the derived object with notification::transport_register.
///
class remote_transport : public transport
{
    friend class detail::network_engine;

    // @brief Not allowed to copy this object.
    remote_transport ( const remote_transport& ) = delete;
    // @brief Not allowed to copy this object.
    remote_transport& operator= ( const remote_transport& ) = delete;

    public:
    //-------------------------------------------------------------------------

    /// @brief Constructor
    remote_transport ();
    /// @brief Destructor
    ~remote_transport () override;

    /// @brief Sharing settings, read when the transport is registered
    transport_settings& settings () noexcept;
    /// @brief Sharing settings, read when the transport is registered
    const transport_settings& settings () const noexcept;

    /// @brief Attach an authenticator (or nullptr for none), before registering the transport
    void authenticator ( std::shared_ptr<prime::authenticator> auth ) noexcept;
    /// @brief The attached authenticator, or nullptr
    std::shared_ptr<prime::authenticator> authenticator () const noexcept;

    /// @brief Other stores currently known (filled by the start-up protocol)
    std::vector<peer_info> peers () const;
    /// @brief This node's id while registered (empty otherwise)
    std::string node_id () const;

    /// @brief Check the settings and start sharing; false if they are invalid or sharing isn't built in
    bool attach ( delivery_target &target ) final;
    /// @brief Stop sharing; reports made afterwards are ignored
    void detach () final;
    /// @brief Deliver now, and send if the carrier is shared
    bool forward ( const package &pkg ) final;
    /// @brief Deliver on the carrier's thread, and send if the carrier is shared
    bool dispatch ( const package &pkg ) final;

    protected:
    //-------------------------------------------------------------------------

    /// @brief Send one whole frame to the network; must not block. Return false if it couldn't be accepted.
    virtual bool send ( const uint8_t *data, size_t len ) noexcept = 0;
    /// @brief Largest frame, in bytes, that send() accepts
    virtual size_t max_frame_size () const noexcept = 0;
    /// @brief True if frames are encrypted on the wire (reported in events only)
    virtual bool encrypted () const noexcept = 0;
    /// @brief True if frames from one sender arrive whole and in the order sent
    virtual bool ordered () const noexcept;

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

    /// @brief The engine, if this package's carrier is shared and sharing is running; null otherwise
    std::shared_ptr<detail::network_engine> sharing ( const package &pkg );

    transport_settings                      settings_;          ///< sharing settings
    std::shared_ptr<prime::authenticator>   auth_;              ///< optional authenticator
    std::atomic<delivery_target*>           target_{nullptr};   ///< where packages are delivered (kept after detach)
    std::shared_ptr<detail::network_engine> engine_;            ///< sharing engine while attached
    mutable std::mutex                      engine_mutex_;      ///< protects engine_ (never held while stopping it)
};

}
