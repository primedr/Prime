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

#include "prime_frame.h"
#include "prime_package.h"
#include "prime_services.h"
#include "prime_value.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace prime
{

class notification;

namespace detail
{

///-----------------------------------------------------------------------------
/// @brief   Shares a notification instance's shared carriers over one transport.
///
/// Created by notification::transport_register and destroyed by
/// transport_unregister. It runs one thread. Transport reports only queue work
/// and wake that thread; everything else (encoding, sending, decoding,
/// delivering, events) happens on it. The engine's own lock is only held for
/// queue operations, never while calling into the notification instance.
///
class network_engine
{
    // @brief Not allowed to copy this object.
    network_engine ( const network_engine& ) = delete;
    // @brief Not allowed to copy this object.
    network_engine& operator= ( const network_engine& ) = delete;

    public:
    //-------------------------------------------------------------------------

    /// @brief Constructor – reads the transport's settings and authenticator
    network_engine ( notification &owner, std::shared_ptr<prime::transport> trans );
    /// @brief Destructor – stops the engine if still running
    ~network_engine ();

    /// @brief Connect to the transport and start the engine thread
    void start ();
    /// @brief Disconnect from the transport and stop; no reports are handled afterwards
    void stop ();

    /// @brief This node's id
    const std::string& node_id () const noexcept;
    /// @brief The transport being shared over
    const std::shared_ptr<prime::transport>& transport () const noexcept;

    /// @brief Stamp a package being published locally on a shared carrier: origin and hybrid logical clock
    void stamp ( pkg_header &hdr );
    /// @brief A package was delivered on a shared carrier; send it if it was published here
    void shared_delivered ( const package &pkg );

    private:
    //-------------------------------------------------------------------------

    class sink;

    /// @brief The transport's network is up
    void on_opened ();
    /// @brief The transport's network is down
    void on_closed ();
    /// @brief A frame arrived
    void on_received ( const uint8_t *data, size_t len );
    /// @brief The transport reported an error
    void on_error ( int code, const std::string &what );

    /// @brief Engine thread
    void thread_entry ();
    /// @brief Decode and deliver one received frame
    void handle_frame ( const std::vector<uint8_t> &bytes );
    /// @brief Encode, sign and send one package; false if the transport refused it
    bool send_package ( const package &pkg );
    /// @brief Send queued packages in order while the transport accepts them
    void flush_offline ();
    /// @brief Add a package to the offline queue, dropping the oldest if full
    void queue_offline ( package pkg );
    /// @brief True if this package id was already seen; records it otherwise
    bool seen_before ( const pkg_header &hdr, uint64_t now );
    /// @brief Forget package ids older than the dedupe time
    void prune_seen ( uint64_t now );
    /// @brief Note the newest timestamp seen on a carrier, for the hybrid logical clock
    void note_timestamp ( const std::string &car, uint64_t ts );
    /// @brief Queue a prime.status event, published by the engine thread
    void post_event ( const std::string &topic, value payload );

    using package_key = std::tuple<std::string, uint64_t, uint64_t>;    ///< (origin, run, id)

    notification                            &owner_;        ///< notification instance being shared
    std::shared_ptr<prime::transport>        transport_;    ///< transport carrying frames
    std::shared_ptr<prime::authenticator>    auth_;         ///< transport's authenticator, or null
    transport_settings                       settings_;     ///< settings read at registration
    std::string                              node_id_;      ///< this node's id
    std::shared_ptr<sink>                    sink_;         ///< receives transport reports

    std::thread                              thread_;       ///< engine thread
    std::mutex                               mutex_;        ///< protects the members below
    std::condition_variable                  wake_;         ///< wakes the engine thread
    bool                                     stopping_ = false;     ///< engine is stopping
    bool                                     open_     = false;     ///< transport reports its network up
    bool                                     flush_    = false;     ///< offline queue should be sent
    std::deque<std::vector<uint8_t>>         inbound_;      ///< frames waiting to be handled
    std::deque<package>                      outbound_;     ///< packages waiting to be sent
    std::deque<std::pair<std::string, value>> events_;      ///< events waiting to be published

    std::mutex                               clock_mutex_;  ///< protects newest_seen_
    std::map<std::string, uint64_t>          newest_seen_;  ///< newest timestamp per shared carrier

    // Engine thread only
    std::deque<package>                      offline_;      ///< packages held while they can't be sent
    std::map<package_key, uint64_t>          seen_;         ///< package ids seen, with when they were first seen
    uint64_t                                 last_prune_ = 0;   ///< when seen_ was last pruned
};

}

}
