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

#include "prime_remote_transport.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

namespace prime
{

class loopback_hub;

///-----------------------------------------------------------------------------
/// @brief   A transport that connects stores in the same process through a loopback_hub.
///
/// Every frame sent by one open transport reaches every other open transport on
/// the same hub. Register it with notification::transport_register, then call
/// open() to report that the "network" is up. Used by tests and examples, and
/// as a model for writing a real transport.
///
class loopback_transport : public remote_transport
{
    friend class loopback_hub;

    public:
    //-------------------------------------------------------------------------

    /// @brief Destructor – leaves the hub
    ~loopback_transport () override;

    /// @brief Report the network up; frames are sent and received from now on
    void open ();
    /// @brief Report the network down; frames are neither sent nor received until reopened
    void close ();
    /// @brief True while open
    bool is_open () const noexcept;

    protected:
    //-------------------------------------------------------------------------

    /// @brief Send a frame to every other open transport on the hub; false if closed or too large
    bool send ( const uint8_t *data, size_t len ) noexcept override;
    /// @brief Largest frame accepted
    size_t max_frame_size () const noexcept override;
    /// @brief Loopback frames are never encrypted
    bool encrypted () const noexcept override;

    private:
    //-------------------------------------------------------------------------

    /// @brief Constructor, used by loopback_hub::connect
    loopback_transport ( std::weak_ptr<loopback_hub> hub, size_t max_frame );
    /// @brief Hand a frame to Prime if open
    void deliver ( const std::vector<uint8_t> &frame );

    std::weak_ptr<loopback_hub>     hub_;               ///< hub this transport belongs to
    size_t                          max_frame_;         ///< largest frame accepted
    std::atomic<bool>               open_{false};       ///< true while open
};

///-----------------------------------------------------------------------------
/// @brief   An in-process "network" joining loopback transports, with optional faults.
///
/// In the default mode frames are delivered as soon as they are sent (or after
/// the configured latency, on the hub's own thread). In deterministic mode
/// nothing moves until deliver_all() is called, so tests control exactly when
/// frames arrive. Faults (drop, duplicate, reorder) use a seeded random
/// generator, so a test sees the same faults on every run.
///
class loopback_hub : public std::enable_shared_from_this<loopback_hub>
{
    friend class loopback_transport;

    // @brief Not allowed to copy this object.
    loopback_hub ( const loopback_hub& ) = delete;
    // @brief Not allowed to copy this object.
    loopback_hub& operator= ( const loopback_hub& ) = delete;

    public:
    //-------------------------------------------------------------------------

    /// @brief Fault settings applied to every frame
    struct faults
    {
        uint64_t latency_us = 0;    ///< delay before delivery (ignored in deterministic mode)
        double   drop       = 0;    ///< chance a frame is lost, 0 to 1
        double   duplicate  = 0;    ///< chance a frame is delivered twice, 0 to 1
        double   reorder    = 0;    ///< chance a pending frame is moved later in the queue, 0 to 1
    };

    /// @brief Create a hub (use std::make_shared or loopback_hub::create)
    static std::shared_ptr<loopback_hub> create ( bool deterministic = false, size_t max_frame = 65536, uint32_t seed = 1 );
    /// @brief Destructor – stops the delivery thread
    ~loopback_hub ();

    /// @brief Create a transport joined to this hub (initially closed)
    std::shared_ptr<loopback_transport> connect ();
    /// @brief Change the fault settings
    void set_faults ( const faults &f );
    /// @brief Deliver every pending frame now; returns how many were delivered
    size_t deliver_all ();
    /// @brief Number of frames waiting to be delivered
    size_t pending () const;

    private:
    //-------------------------------------------------------------------------

    /// @brief A frame on its way
    struct transit
    {
        uint64_t                                due_us;     ///< when it may be delivered
        const loopback_transport               *from;       ///< sender, compared only (never delivered back to it)
        std::vector<uint8_t>                    bytes;      ///< frame
    };

    /// @brief Constructor, used by create
    loopback_hub ( bool deterministic, size_t max_frame, uint32_t seed );
    /// @brief Accept a frame from a transport
    void submit ( const loopback_transport *from, const uint8_t *data, size_t len );
    /// @brief Deliver one frame to every open transport except its sender
    void fan_out ( const transit &frame );
    /// @brief Delivery thread for latency mode
    void thread_entry ();
    /// @brief Microseconds on a steady clock
    static uint64_t steady_us ();

    bool                                            deterministic_;     ///< frames wait for deliver_all()
    size_t                                          max_frame_;         ///< largest frame transports accept
    faults                                          faults_;            ///< current faults
    std::mt19937                                    rng_;               ///< fault decisions
    std::vector<std::weak_ptr<loopback_transport>>  members_;           ///< joined transports
    std::deque<transit>                             pending_;           ///< frames not yet delivered
    mutable std::mutex                              mutex_;             ///< protects the members above
    std::condition_variable                         wake_;              ///< wakes the delivery thread
    std::thread                                     thread_;            ///< delivery thread (latency mode)
    bool                                            stopping_ = false;  ///< delivery thread should stop
};

}
