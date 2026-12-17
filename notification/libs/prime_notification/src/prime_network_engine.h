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
#include "prime_remote_transport.h"
#include "prime_services.h"
#include "prime_transport.h"
#include "prime_value.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace prime
{

namespace detail
{

///-----------------------------------------------------------------------------
/// @brief   The sharing machinery inside a remote_transport.
///
/// Created when a remote transport is attached and stopped when it is detached.
/// It runs one thread. Transport reports only queue work and wake that thread;
/// everything else (encoding, sending, decoding, delivering, the start-up
/// protocol on prime.link, events) happens on it. The engine's own lock is only
/// held for queue operations, never while calling the delivery target or the
/// transport.
///
/// Start-up protocol: when the transport opens, the engine announces itself and
/// collects peers for the discovery window, then synchronises every shared
/// carrier from the oldest peer that has values for it. A carrier's own publishes are
/// held until it is synchronised. Discovery continues afterwards: peers are
/// added whenever they are heard from, dropped when silent, removed when they
/// leave.
///
/// Timers (discovery window, heartbeats, peer and synchronisation timeouts,
/// duplicate pruning) run on the steady clock, so a timestamper whose time jumps
/// can't stall or hurry them. The timestamper gives package timestamps, this
/// store's start time and the times reported by peers().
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
    network_engine ( delivery_target &target, remote_transport &trans );
    /// @brief Destructor – stops the engine if still running
    ~network_engine ();

    /// @brief Start the engine thread
    void start ();
    /// @brief Stop the engine thread; reports arriving afterwards are ignored
    void stop ();

    /// @brief This node's id
    const std::string& node_id () const noexcept;
    /// @brief Other stores currently known
    std::vector<peer_info> peers () const;

    /// @brief Stamp a package being published locally on a shared carrier: origin and hybrid logical clock
    void stamp ( pkg_header &hdr );
    /// @brief Queue a package published here on a shared carrier for sending
    void send_later ( const package &pkg );

    /// @brief The transport's network is up
    void on_opened ();
    /// @brief The transport's network is down
    void on_closed ();
    /// @brief A frame arrived
    void on_received ( const uint8_t *data, size_t len );
    /// @brief The transport reported an error
    void on_error ( int code, const std::string &what );

    private:
    //-------------------------------------------------------------------------

    /// @brief Where a shared carrier is in its synchronisation
    enum class sync_step : uint8_t
    {
        WAITING,        ///< waiting for discovery to finish (or the transport to open)
        SYNCING,        ///< asked a peer, waiting for its answer
        DONE            ///< synchronised; publishes are sent as they happen
    };

    /// @brief Synchronisation state of one shared carrier
    struct sync_state
    {
        sync_step                step     = sync_step::WAITING;    ///< current step
        std::vector<std::string> sources;                           ///< peers to ask, oldest first
        size_t                   next     = 0;                      ///< next peer in sources to ask
        std::string              from;                              ///< peer asked (or synchronised from)
        uint64_t                 deadline = 0;                      ///< when to give up on the peer asked
        int64_t                  received = 0;                      ///< values the peer sent
        bool                     timed_out = false;                 ///< a peer asked didn't answer in time (or left)
        uint32_t                 retries  = 0;                      ///< retries since the last successful synchronisation
        uint64_t                 retry_at = 0;                      ///< when to try again after timeouts (0: not scheduled)
        bool                     found_none = false;                ///< finished without any peer serving it
        std::deque<package>      pending;                           ///< publishes held until synchronised
    };

    /// @brief Engine thread
    void thread_entry ();
    /// @brief Mark a known peer as heard from now
    void heard_from ( const std::string &node, uint64_t now );
    /// @brief Track carriers registered or unregistered as shared
    void refresh_carriers ();
    /// @brief Run the start-up protocol's timers: discovery, synchronisation, heartbeats, peer timeouts
    void tick ( bool is_open, uint64_t now );
    /// @brief Send a publish now, or hold it until its carrier is synchronised
    void route ( package pkg );
    /// @brief Handle a prime.link message addressed to this node (or to everyone)
    void handle_link ( const package &pkg, uint64_t now );
    /// @brief Add or refresh a peer; a new peer found after discovery restarts carriers that found no one
    void note_peer ( const std::string &node, uint64_t start, bool source, uint64_t now );
    /// @brief True if the node is a known peer that announced itself as a source of truth
    bool is_source ( const std::string &node ) const;
    /// @brief This store's announcement: node id, start time, source flag
    value hello () const;
    /// @brief Build a prime.link message
    package link_package ( const std::string &topic, value payload );
    /// @brief Send queued synchronisation replies in order while the transport accepts them
    void flush_replies ();
    /// @brief Remove a peer, with the given event; carriers waiting on it ask the next peer
    void remove_peer ( const std::string &node, const char *event, uint64_t now );
    /// @brief Start synchronising a carrier from the peers known now
    void begin_sync ( const std::string &car, sync_state &st, uint64_t now );
    /// @brief Ask the next peer, or finish if there is none
    void ask_next ( const std::string &car, sync_state &st, uint64_t now );
    /// @brief Mark a carrier synchronised and send its held publishes
    void finish_sync ( const std::string &car, sync_state &st );
    /// @brief Answer a peer's synchronisation request
    void serve_sync ( const std::string &requester, const value &request );
    /// @brief Send a prime.link message, to one node or (with to empty) to everyone
    void send_link ( const std::string &topic, value payload, const std::string &to = std::string() );
    /// @brief Decode and deliver one received frame
    void handle_frame ( const std::vector<uint8_t> &bytes );
    /// @brief Encode, sign and send one package, optionally addressed and flagged; false if the transport refused it
    bool send_package ( const package &pkg, const std::string &to = std::string(), uint8_t flags = 0 );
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

    /// @brief A synchronisation reply waiting to be sent
    struct reply
    {
        package     pkg;                ///< value or sync_complete
        std::string to;                 ///< requester
        uint8_t     flags = 0;          ///< pkg_flag::SYNC_REPLY for values
    };

    delivery_target                         &target_;       ///< notification instance being shared
    remote_transport                        &transport_;    ///< transport carrying frames
    std::shared_ptr<prime::authenticator>    auth_;         ///< transport's authenticator, or null
    transport_settings                       settings_;     ///< settings read at registration
    std::string                              node_id_;      ///< this node's id
    uint64_t                                 start_us_;     ///< when sharing started (peers compare these to find the oldest)
    uint64_t                                 link_run_;     ///< run number for prime.link messages
    uint64_t                                 link_id_ = 0;  ///< last prime.link message number

    /// @brief A known peer: what peers() reports, and when it was last heard on the steady clock
    struct peer_entry
    {
        peer_info   info;               ///< reported by peers() (times from the timestamper)
        uint64_t    heard = 0;          ///< last heard, steady clock µs (for the timeout)
    };

    mutable std::mutex                       peers_mutex_;  ///< protects peers_
    std::map<std::string, peer_entry>        peers_;        ///< other stores, by node id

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
    std::deque<reply>                        replies_;      ///< synchronisation replies, sync_complete last for each request
    std::set<uint64_t>                       conflicts_;    ///< runs of other stores seen using this node id (reported once each)
    std::map<package_key, uint64_t>          seen_;         ///< package ids seen, with when they were first seen
    uint64_t                                 last_prune_ = 0;   ///< when seen_ was last pruned
    bool                                     was_open_     = false; ///< transport was open at the last tick
    bool                                     discovering_  = false; ///< in the initial discovery window
    uint64_t                                 discovery_end_ = 0;    ///< when the initial discovery window ends
    uint64_t                                 last_heartbeat_ = 0;   ///< when the last heartbeat was sent
    uint64_t                                 last_refresh_ = 0;     ///< when shared carriers were last listed
    std::map<std::string, sync_state>        syncs_;        ///< synchronisation state per shared carrier
};

}

}
