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

#include "prime_network_engine.h"
#include "prime_remote_transport.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>

using namespace prime;
using namespace prime::detail;

namespace
{

constexpr auto     WAKE_INTERVAL  = std::chrono::milliseconds(100);    ///< longest the engine sleeps (retries, pruning)
constexpr uint64_t PRUNE_INTERVAL = 1'000'000;                         ///< how often seen ids are pruned, in µs
const std::string  LINK_CARRIER   = "prime.link";                      ///< internal start-up protocol carrier

///-----------------------------------------------------------------------------
/// A random 128-bit node id as 32 hex characters.
///
std::string random_node_id
()
{
    std::random_device rd;
    std::string id;
    char buf[9];

    for ( int k = 0; k < 4; ++k )
    {
        std::snprintf(buf, sizeof(buf), "%08x", static_cast<unsigned>(rd()));
        id += buf;
    }

    return id;
}

///-----------------------------------------------------------------------------
/// Microseconds on the steady clock: for timers only, never sent or reported.
///
uint64_t steady_us
()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

///-----------------------------------------------------------------------------
/// A random 64-bit number.
///
uint64_t random_u64
()
{
    std::random_device rd;
    return (static_cast<uint64_t>(rd()) << 32) | static_cast<uint64_t>(rd());
}

///-----------------------------------------------------------------------------
/// A value as an unsigned timestamp (0 if missing or not a number).
///
uint64_t as_time
(
    const value *val                ///< value read from a prime.link payload
)
{
    if ( !val || !val->is_int() )
        return 0;

    const int64_t t = val->as_int();
    return t > 0 ? static_cast<uint64_t>(t) : 0;
}

}

///-----------------------------------------------------------------------------
///
network_engine::network_engine
(
    delivery_target &target,                    ///< notification instance to share
    remote_transport &trans                     ///< transport carrying frames
)
: target_(target),
  transport_(trans),
  auth_(trans.authenticator()),
  settings_(trans.settings()),
  node_id_(settings_.node_id.empty() ? random_node_id() : settings_.node_id),
  start_us_(target.now_us()),
  link_run_(random_u64())
{
}

///-----------------------------------------------------------------------------
///
network_engine::~network_engine
()
{
    stop();
}

///-----------------------------------------------------------------------------
///
void network_engine::start
()
{
    thread_ = std::thread(&network_engine::thread_entry, this);
}

///-----------------------------------------------------------------------------
///
void network_engine::stop
()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }

    wake_.notify_all();

    if ( thread_.joinable() )
        thread_.join();
}

///-----------------------------------------------------------------------------
///
const std::string& network_engine::node_id
()
const noexcept
{
    return node_id_;
}

///-----------------------------------------------------------------------------
///
std::vector<peer_info> network_engine::peers
()
const
{
    std::lock_guard<std::mutex> lock(peers_mutex_);

    std::vector<peer_info> list;
    list.reserve(peers_.size());

    for ( const auto &entry : peers_ )
        list.push_back(entry.second.info);

    return list;
}

///-----------------------------------------------------------------------------
/// The hybrid logical clock: a package is never stamped earlier than the
/// newest timestamp seen on its carrier, so a reply always sorts after the
/// package it answers even when clocks disagree.
///
void network_engine::stamp
(
    pkg_header &hdr                 ///< header of a package being published here
)
{
    hdr.origin = node_id_;

    std::lock_guard<std::mutex> lock(clock_mutex_);

    uint64_t &newest = newest_seen_[hdr.carrier];

    if ( hdr.timestamp_us <= newest )
    {
        hdr.timestamp_us = newest + 1;
        hdr.timestamp    = timestamp_format(hdr.timestamp_us);
    }

    newest = hdr.timestamp_us;
}

///-----------------------------------------------------------------------------
///
void network_engine::send_later
(
    const package &pkg              ///< package published here on a shared carrier
)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);

        if ( stopping_ )
            return;

        if ( outbound_.size() >= settings_.queue_size )
        {
            outbound_.pop_front();
            events_.emplace_back("offline_queue_full", value::map_t{ { "dropped", value(1) } });
        }

        outbound_.push_back(pkg);
    }

    wake_.notify_one();
}

///-----------------------------------------------------------------------------
///
void network_engine::on_opened
()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        open_  = true;
        flush_ = true;
        events_.emplace_back("transport_opened", value::map_t{ { "encrypted", value(transport_.encrypted()) } });
    }

    wake_.notify_one();
}

///-----------------------------------------------------------------------------
///
void network_engine::on_closed
()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        open_ = false;
        events_.emplace_back("transport_closed", value::map());
    }

    wake_.notify_one();
}

///-----------------------------------------------------------------------------
///
void network_engine::on_received
(
    const uint8_t *data,            ///< frame bytes
    size_t len                      ///< frame length
)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);

        if ( stopping_ )
            return;

        if ( len > settings_.limits.max_total )
        {
            events_.emplace_back("dropped", value::map_t{ { "reason", value("too_large") } });
            return;     // refused before copying
        }

        if ( inbound_.size() >= settings_.queue_size )
        {
            events_.emplace_back("dropped", value::map_t{ { "reason", value("queue_full") } });
            return;
        }

        inbound_.emplace_back(data, data + len);
    }

    wake_.notify_one();
}

///-----------------------------------------------------------------------------
///
void network_engine::on_error
(
    int code,                       ///< transport-defined error code
    const std::string &what         ///< description
)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        events_.emplace_back("transport_error", value::map_t{ { "code", value(code) }, { "what", value(what) } });
    }

    wake_.notify_one();
}

///-----------------------------------------------------------------------------
///
void network_engine::post_event
(
    const std::string &topic,       ///< prime.status topic
    value payload                   ///< event details
)
{
    std::lock_guard<std::mutex> lock(mutex_);
    events_.emplace_back(topic, std::move(payload));
}

///-----------------------------------------------------------------------------
///
void network_engine::thread_entry
()
{
    while ( true )
    {
        std::deque<std::vector<uint8_t>>          inbound;
        std::deque<package>                       outbound;
        std::deque<std::pair<std::string, value>> events;
        bool is_open = false;
        bool flush   = false;
        bool stop    = false;

        {
            std::unique_lock<std::mutex> lock(mutex_);

            wake_.wait_for(lock, WAKE_INTERVAL, [this]
            {
                return stopping_ || flush_ || !inbound_.empty() || !outbound_.empty() || !events_.empty();
            });

            stop = stopping_;
            inbound.swap(inbound_);
            outbound.swap(outbound_);
            events.swap(events_);
            is_open = open_;
            flush   = flush_;
            flush_  = false;
        }

        // Nothing below holds the engine lock, so calls to the delivery target and transport are safe

        if ( stop )
        {
            if ( is_open )
                send_link("leave", value::map_t{ { "node", value(node_id_) } });

            return;
        }

        for ( auto &ev : events )
            target_.publish_status(ev.first, std::move(ev.second));

        refresh_carriers();

        for ( const auto &bytes : inbound )
            handle_frame(bytes);

        for ( auto &pkg : outbound )
            route(std::move(pkg));                  // keeps order with anything already waiting

        const uint64_t now = steady_us();

        tick(is_open, now);

        if ( is_open && !replies_.empty() )
            flush_replies();

        if ( is_open && (flush || !offline_.empty()) )
            flush_offline();

        if ( now < last_prune_ || now - last_prune_ >= PRUNE_INTERVAL )
        {
            prune_seen(now);
            last_prune_ = now;
        }

        // Events raised while handling frames and sending
        std::deque<std::pair<std::string, value>> late_events;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            late_events.swap(events_);
        }

        for ( auto &ev : late_events )
            target_.publish_status(ev.first, std::move(ev.second));
    }
}

///-----------------------------------------------------------------------------
///
void network_engine::handle_frame
(
    const std::vector<uint8_t> &bytes   ///< frame from the transport
)
{
    value envelope;
    frame_status status = frame::decode(bytes.data(), bytes.size(), auth_.get(), settings_.limits, envelope);

    package pkg;
    std::string to;

    if ( status == frame_status::OK )
        status = frame::open(envelope, pkg, to);

    if ( status != frame_status::OK )
    {
        post_event("dropped", value::map_t{ { "reason", value(frame::reason(status)) } });
        return;
    }

    const pkg_header &hdr = pkg.header();
    const uint64_t now = steady_us();

    if ( hdr.origin == node_id_ )
    {
        // Start-up messages: our own come back on broadcast networks; any other
        // run means another store is using this node id
        if ( hdr.carrier == LINK_CARRIER )
        {
            if ( hdr.run != link_run_ && conflicts_.insert(hdr.run).second )
                post_event("node_conflict", value::map_t{ { "node", value(node_id_) } });

            return;
        }

        // Packages: drop only those this store sent (a broadcast network echoes
        // them back). Ours from before a restart are accepted like any other store's.
        if ( seen_.count(package_key{hdr.origin, hdr.run, hdr.id}) != 0 )
            return;
    }

    // Messages addressed to another node are for that node only (checked before
    // duplicates, so seeing another node's reply never hides this node's own)
    if ( !to.empty() && to != node_id_ )
    {
        heard_from(hdr.origin, now);    // still a sign the sender is alive
        return;
    }

    if ( hdr.carrier == LINK_CARRIER )
    {
        if ( seen_before(hdr, now) )
            post_event("dropped", value::map_t{ { "reason", value("duplicate") }, { "carrier", value(hdr.carrier) } });
        else
            handle_link(pkg, now);

        return;
    }

    // Checked before duplicates: a package refused here isn't remembered, so it
    // is accepted if it comes again once the carrier is shared (a sync reply)
    if ( !target_.carrier_shared(hdr.carrier) )
    {
        post_event("dropped", value::map_t{ { "reason", value("not_shared") }, { "carrier", value(hdr.carrier) } });
        return;
    }

    if ( seen_before(hdr, now) )
    {
        post_event("dropped", value::map_t{ { "reason", value("duplicate") }, { "carrier", value(hdr.carrier) } });
        return;
    }

    note_timestamp(hdr.carrier, hdr.timestamp_us);
    target_.deliver_queued(pkg);
}

///-----------------------------------------------------------------------------
///
bool network_engine::send_package
(
    const package &pkg,             ///< package to send
    const std::string &to,          ///< node it is addressed to, or empty for everyone
    uint8_t flags                   ///< flags to send (pkg_flag::SYNC_REPLY for synchronisation replies)
)
{
    const pkg_header &hdr = pkg.header();
    value envelope;

    if ( !frame::envelope(pkg, to, envelope) )
    {
        post_event("send_failed", value::map_t{ { "reason", value("no_codec") },
                                                { "carrier", value(hdr.carrier) }, { "topic", value(hdr.topic) } });
        return true;    // nothing to retry
    }

    if ( flags != 0 )
        envelope["f"] = static_cast<int>(flags);

    std::vector<uint8_t> bytes;

    if ( !frame::encode(envelope, settings_.encoding, auth_.get(), bytes) )
    {
        post_event("send_failed", value::map_t{ { "reason", value("auth_refused") },
                                                { "carrier", value(hdr.carrier) }, { "topic", value(hdr.topic) } });
        return true;
    }

    if ( bytes.size() > transport_.max_frame_size() )
    {
        post_event("send_failed", value::map_t{ { "reason", value("too_large") },
                                                { "carrier", value(hdr.carrier) }, { "topic", value(hdr.topic) } });
        return true;
    }

    return transport_.send(bytes.data(), bytes.size());
}

///-----------------------------------------------------------------------------
///
void network_engine::flush_offline
()
{
    while ( !offline_.empty() )
    {
        if ( !send_package(offline_.front()) )
            return;     // transport refused; retried on the next wake

        offline_.pop_front();
    }
}

///-----------------------------------------------------------------------------
///
void network_engine::queue_offline
(
    package pkg                     ///< package to hold until it can be sent
)
{
    if ( offline_.size() >= settings_.queue_size )
    {
        offline_.pop_front();
        post_event("offline_queue_full", value::map_t{ { "dropped", value(1) } });
    }

    offline_.push_back(std::move(pkg));
}

///-----------------------------------------------------------------------------
///
bool network_engine::seen_before
(
    const pkg_header &hdr,          ///< header of a received package
    uint64_t now                    ///< current time, steady clock µs
)
{
    return !seen_.emplace(package_key{hdr.origin, hdr.run, hdr.id}, now).second;
}

///-----------------------------------------------------------------------------
///
void network_engine::prune_seen
(
    uint64_t now                    ///< current time, steady clock µs
)
{
    for ( auto itr = seen_.begin(); itr != seen_.end(); )
    {
        if ( now > itr->second && now - itr->second > settings_.dedupe_us )
            itr = seen_.erase(itr);
        else
            ++itr;
    }
}

///-----------------------------------------------------------------------------
///
void network_engine::note_timestamp
(
    const std::string &car,         ///< carrier name
    uint64_t ts                     ///< timestamp of a received package
)
{
    std::lock_guard<std::mutex> lock(clock_mutex_);

    uint64_t &newest = newest_seen_[car];

    if ( ts > newest )
        newest = ts;
}

///-----------------------------------------------------------------------------
/// Listing carriers takes the notification instance's carrier lock, so it is
/// done at most once per wake interval, and at once when a publish names a
/// carrier not yet tracked (see route()).
///
void network_engine::refresh_carriers
()
{
    const uint64_t now = steady_us();

    if ( now >= last_refresh_ && now - last_refresh_ < static_cast<uint64_t>(WAKE_INTERVAL.count()) * 1000 )
        return;

    last_refresh_ = now;

    const std::vector<std::string> shared = target_.shared_carriers();

    for ( const auto &car : shared )
        syncs_.try_emplace(car);            // new carriers start WAITING

    for ( auto itr = syncs_.begin(); itr != syncs_.end(); )
    {
        if ( std::find(shared.begin(), shared.end(), itr->first) == shared.end() )
            itr = syncs_.erase(itr);        // no longer shared: held publishes go with it
        else
            ++itr;
    }
}

///-----------------------------------------------------------------------------
///
void network_engine::route
(
    package pkg                     ///< package published here on a shared carrier
)
{
    // Remembered as seen, so this store recognises its own package if it comes back
    const pkg_header &hdr = pkg.header();
    seen_.emplace(package_key{hdr.origin, hdr.run, hdr.id}, steady_us());

    sync_state &st = syncs_[hdr.carrier];

    if ( st.step == sync_step::DONE )
    {
        queue_offline(std::move(pkg));
        return;
    }

    if ( st.pending.size() >= settings_.queue_size )
    {
        st.pending.pop_front();
        post_event("offline_queue_full", value::map_t{ { "dropped", value(1) } });
    }

    st.pending.push_back(std::move(pkg));
}

///-----------------------------------------------------------------------------
///
void network_engine::tick
(
    bool is_open,                   ///< transport reports its network up
    uint64_t now                    ///< current time, steady clock µs
)
{
    // The network went down: carriers synchronise again when it comes back
    if ( !is_open )
    {
        if ( was_open_ )
        {
            was_open_    = false;
            discovering_ = false;

            for ( auto &entry : syncs_ )
                entry.second.step = sync_step::WAITING;

            replies_.clear();   // requesters ask again when the network is back
        }

        return;
    }

    // The network came up: announce this node and collect peers
    if ( !was_open_ )
    {
        was_open_       = true;
        discovering_    = true;
        discovery_end_  = now + settings_.discovery_window_us;
        last_heartbeat_ = now;

        for ( auto &entry : syncs_ )
            entry.second.step = sync_step::WAITING;

        post_event("discovery_started", value::map_t{ { "peers", value(static_cast<int64_t>(peers().size())) } });
        send_link("discover", hello());
    }

    if ( discovering_ && now >= discovery_end_ )
    {
        discovering_ = false;
        post_event("discovery_finished", value::map_t{ { "peers", value(static_cast<int64_t>(peers().size())) } });
    }

    // Heartbeats
    if ( now - last_heartbeat_ >= settings_.heartbeat_us )
    {
        last_heartbeat_ = now;
        send_link("heartbeat", hello());
    }

    // Peers that went silent
    std::vector<std::string> silent;
    {
        std::lock_guard<std::mutex> lock(peers_mutex_);

        for ( const auto &entry : peers_ )
        {
            if ( now > entry.second.heard && now - entry.second.heard > settings_.peer_timeout_us )
                silent.push_back(entry.first);
        }
    }

    for ( const auto &node : silent )
        remove_peer(node, "peer_dropped", now);

    if ( discovering_ )
        return;

    // Synchronisation: start waiting carriers, move on from peers that didn't answer
    for ( auto &entry : syncs_ )
    {
        sync_state &st = entry.second;

        if ( st.step == sync_step::WAITING )
        {
            begin_sync(entry.first, st, now);
        }
        else if ( st.step == sync_step::SYNCING && now >= st.deadline )
        {
            st.timed_out = true;
            ask_next(entry.first, st, now);
        }
        else if ( st.step == sync_step::DONE && st.retry_at != 0 && now >= st.retry_at )
        {
            st.retry_at = 0;

            std::lock_guard<std::mutex> lock(peers_mutex_);
            if ( !peers_.empty() )
                st.step = sync_step::WAITING;     // try again next tick
        }
    }
}

///-----------------------------------------------------------------------------
///
void network_engine::handle_link
(
    const package &pkg,             ///< prime.link message
    uint64_t now                    ///< current time, steady clock µs
)
{
    const pkg_header &hdr = pkg.header();
    const std::string &node = hdr.origin;

    if ( pkg.is_empty() )
        return;

    const value *payload = nullptr;

    try
    {
        payload = &pkg.content<value>();
    }
    catch ( ... )
    {
        post_event("dropped", value::map_t{ { "reason", value("bad_link") } });
        return;
    }

    // Every message is a sign of life; most also say when the sender started
    if ( const value *start = payload->find("start") )
    {
        const value *source = payload->find("source");
        note_peer(node, as_time(start), source && source->is_bool() && source->as_bool(), now);
    }
    else
    {
        heard_from(node, now);
    }

    const std::string &topic = hdr.topic;

    if ( topic == "discover" )
    {
        send_link("discover_reply", hello(), node);
    }
    else if ( topic == "leave" )
    {
        remove_peer(node, "peer_left", now);
    }
    else if ( topic == "sync_request" )
    {
        serve_sync(node, *payload);
    }
    else if ( topic == "sync_unavailable" || topic == "sync_complete" )
    {
        const value *car = payload->find("carrier");

        if ( !car || !car->is_string() )
            return;

        auto sitr = syncs_.find(car->as_string());

        if ( sitr == syncs_.end() || sitr->second.step != sync_step::SYNCING || sitr->second.from != node )
            return;         // not waiting on this peer (a late answer after a timeout)

        sync_state &st = sitr->second;

        if ( topic == "sync_unavailable" )
        {
            ask_next(sitr->first, st, now);
        }
        else
        {
            const value *count = payload->find("count");
            st.received = (count && count->is_int()) ? count->as_int() : 0;
            st.retries  = 0;
            st.retry_at = 0;
            finish_sync(sitr->first, st);
        }
    }
    // discover_reply and heartbeat only refresh the peer
}

///-----------------------------------------------------------------------------
///
void network_engine::note_peer
(
    const std::string &node,        ///< peer node id
    uint64_t start,                 ///< when the peer started sharing
    bool source,                    ///< the peer announces itself as a source of truth
    uint64_t now                    ///< current time, steady clock µs
)
{
    bool added       = false;
    bool became_source = false;
    const uint64_t wall = target_.now_us();
    {
        std::lock_guard<std::mutex> lock(peers_mutex_);

        auto pitr = peers_.find(node);

        if ( pitr == peers_.end() )
        {
            peers_.emplace(node, peer_entry{ peer_info{node, start, wall, source}, now });
            added         = true;
            became_source = source;
        }
        else
        {
            if ( start != 0 && pitr->second.info.start_us != start )
            {
                pitr->second.info.start_us = start;     // the peer restarted with the same node id
                added = true;
                became_source = source;
            }

            if ( source && !pitr->second.info.source )
                became_source = true;

            pitr->second.info.source = source;

            pitr->second.info.last_heard_us = wall;
            pitr->second.heard              = now;
        }
    }

    if ( added )
        post_event("peer_joined", value::map_t{ { "node", value(node) }, { "start", value(static_cast<int64_t>(start)) },
                                                { "source", value(source) } });

    if ( (!added && !became_source) || discovering_ )
        return;

    // Found after the initial window: carriers that found no one try again with it,
    // and a source of truth is asked for anything newer than what was synchronised
    // from a store that isn't one
    for ( auto &entry : syncs_ )
    {
        sync_state &st = entry.second;

        if ( st.step != sync_step::DONE )
            continue;

        if ( st.found_none || (became_source && !is_source(st.from)) )
            st.step = sync_step::WAITING;
    }
}

///-----------------------------------------------------------------------------
///
bool network_engine::is_source
(
    const std::string &node         ///< peer node id
)
const
{
    std::lock_guard<std::mutex> lock(peers_mutex_);

    auto pitr = peers_.find(node);
    return pitr != peers_.end() && pitr->second.info.source;
}

///-----------------------------------------------------------------------------
///
value network_engine::hello
()
const
{
    return value::map_t{ { "node", value(node_id_) }, { "start", value(static_cast<int64_t>(start_us_)) },
                         { "source", value(settings_.source) } };
}

///-----------------------------------------------------------------------------
///
void network_engine::remove_peer
(
    const std::string &node,        ///< peer node id
    const char *event,              ///< peer_left or peer_dropped
    uint64_t now                    ///< current time, steady clock µs
)
{
    uint64_t start = 0;
    {
        std::lock_guard<std::mutex> lock(peers_mutex_);

        auto pitr = peers_.find(node);

        if ( pitr == peers_.end() )
            return;

        start = pitr->second.info.start_us;
        peers_.erase(pitr);
    }

    post_event(event, value::map_t{ { "node", value(node) }, { "start", value(static_cast<int64_t>(start)) } });

    for ( auto &entry : syncs_ )
    {
        if ( entry.second.step == sync_step::SYNCING && entry.second.from == node )
        {
            entry.second.timed_out = true;
            ask_next(entry.first, entry.second, now);
        }
    }
}

///-----------------------------------------------------------------------------
/// The source of truth is the oldest peer: earliest start time, then node id.
///
void network_engine::begin_sync
(
    const std::string &car,         ///< carrier name
    sync_state &st,                 ///< its synchronisation state
    uint64_t now                    ///< current time, steady clock µs
)
{
    std::vector<peer_info> known = peers();

    // Sources of truth first, then the oldest (start time, then node id)
    std::sort(known.begin(), known.end(), [](const peer_info &a, const peer_info &b)
    {
        return std::make_tuple(!a.source, a.start_us, a.node) < std::make_tuple(!b.source, b.start_us, b.node);
    });

    st.sources.clear();

    for ( const auto &peer : known )
        st.sources.push_back(peer.node);

    st.next       = 0;
    st.from.clear();
    st.received   = 0;
    st.found_none = false;
    st.timed_out  = false;
    st.retry_at   = 0;
    st.step       = sync_step::SYNCING;

    ask_next(car, st, now);
}

///-----------------------------------------------------------------------------
/// The request lists the newest timestamp held for each topic, so the peer
/// sends only what is newer (or topics not held at all).
///
void network_engine::ask_next
(
    const std::string &car,         ///< carrier name
    sync_state &st,                 ///< its synchronisation state
    uint64_t now                    ///< current time, steady clock µs
)
{
    while ( st.next < st.sources.size() )
    {
        const std::string node = st.sources[st.next++];

        {
            std::lock_guard<std::mutex> lock(peers_mutex_);
            if ( peers_.find(node) == peers_.end() )
                continue;           // left or dropped since the list was made
        }

        value::map_t held;

        for ( const auto &pkg : target_.history_last(car) )
            held[pkg.header().topic] = static_cast<int64_t>(pkg.header().timestamp_us);

        st.from     = node;
        st.deadline = now + settings_.sync_timeout_us;

        post_event("sync_started", value::map_t{ { "carrier", value(car) }, { "from", value(node) } });
        send_link("sync_request", value::map_t{ { "carrier", value(car) }, { "held", value(std::move(held)) } }, node);
        return;
    }

    // Nobody (left) had anything. If a peer didn't answer in time, try again
    // later with backoff (from the sync timeout, doubling, at most a minute).
    st.from.clear();
    st.received   = 0;
    st.found_none = true;

    if ( st.timed_out )
    {
        const uint64_t backoff = std::min<uint64_t>(settings_.sync_timeout_us << std::min<uint32_t>(st.retries, 6),
                                                    60'000'000);
        st.retry_at = now + backoff;
        ++st.retries;
    }

    finish_sync(car, st);
}

///-----------------------------------------------------------------------------
///
void network_engine::finish_sync
(
    const std::string &car,         ///< carrier name
    sync_state &st                  ///< its synchronisation state
)
{
    st.step = sync_step::DONE;

    post_event("sync_finished", value::map_t{ { "carrier", value(car) }, { "from", value(st.from) },
                                              { "received", value(st.received) } });

    while ( !st.pending.empty() )
    {
        queue_offline(std::move(st.pending.front()));
        st.pending.pop_front();
    }
}

///-----------------------------------------------------------------------------
/// Values come from the carrier's history: each topic's last entry newer than
/// the requester holds goes as a normal package on the carrier, with its
/// original header, flagged as a reply and addressed to the requester;
/// sync_complete follows. The transport keeps one sender's frames in order, so
/// the values arrive before sync_complete.
///
/// A store with nothing to offer (carrier not shared, no history, or no values
/// yet) says sync_unavailable, so the requester asks the next oldest peer.
///
void network_engine::serve_sync
(
    const std::string &requester,   ///< node asking
    const value &request            ///< {carrier, held}
)
{
    const value *car = request.find("carrier");

    if ( !car || !car->is_string() )
        return;

    const std::string &name = car->as_string();

    const package_list values = target_.carrier_shared(name) ? target_.history_last(name) : package_list();

    if ( values.empty() )
    {
        send_link("sync_unavailable", value::map_t{ { "carrier", value(name) } }, requester);
        return;
    }

    const value *held = request.find("held");
    std::vector<reply> batch;

    for ( const auto &pkg : values )
    {
        const pkg_header &hdr = pkg.header();
        const value *have = (held && held->is_map()) ? held->find(hdr.topic) : nullptr;

        if ( have && as_time(have) >= hdr.timestamp_us )
            continue;           // the requester already holds this or newer

        batch.push_back(reply{ pkg, requester, pkg_flag::SYNC_REPLY });
    }

    // All or nothing: without room for every value and sync_complete, the
    // requester gets no answer, times out and asks again
    if ( replies_.size() + batch.size() + 1 > settings_.queue_size )
    {
        post_event("dropped", value::map_t{ { "reason", value("queue_full") }, { "carrier", value(name) } });
        return;
    }

    const int64_t count = static_cast<int64_t>(batch.size());

    for ( auto &r : batch )
        replies_.push_back(std::move(r));

    replies_.push_back(reply{ link_package("sync_complete", value::map_t{ { "carrier", value(name) }, { "count", value(count) } }),
                              requester, 0 });
    flush_replies();
}

///-----------------------------------------------------------------------------
/// A refused frame stays at the front and is tried again on the next wake, so
/// each request's values always go before its sync_complete.
///
void network_engine::flush_replies
()
{
    while ( !replies_.empty() )
    {
        const reply &r = replies_.front();

        if ( !send_package(r.pkg, r.to, r.flags) )
            return;

        replies_.pop_front();
    }
}

///-----------------------------------------------------------------------------
/// prime.link messages aren't queued: if the transport refuses one, a later
/// heartbeat or retry takes its place.
///
void network_engine::send_link
(
    const std::string &topic,       ///< message name
    value payload,                  ///< message fields
    const std::string &to           ///< node it is for, or empty for everyone
)
{
    send_package(link_package(topic, std::move(payload)), to);
}

///-----------------------------------------------------------------------------
///
package network_engine::link_package
(
    const std::string &topic,       ///< message name
    value payload                   ///< message fields
)
{
    const uint64_t now = target_.now_us();

    pkg_header hdr(timestamp_format(now), delivery::DISPATCH, delivery::DISPATCH, topic, LINK_CARRIER, sizeof(value));
    hdr.timestamp_us = now;
    hdr.origin       = node_id_;
    hdr.run          = link_run_;
    hdr.id           = ++link_id_;

    return package(hdr, std::move(payload));
}

///-----------------------------------------------------------------------------
///
void network_engine::heard_from
(
    const std::string &node,        ///< peer node id
    uint64_t now                    ///< steady clock µs
)
{
    const uint64_t wall = target_.now_us();

    std::lock_guard<std::mutex> lock(peers_mutex_);

    auto pitr = peers_.find(node);
    if ( pitr == peers_.end() )
        return;

    pitr->second.info.last_heard_us = wall;
    pitr->second.heard              = now;
}
