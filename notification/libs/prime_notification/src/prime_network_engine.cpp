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
#include "prime_notification.h"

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

}

///-----------------------------------------------------------------------------
/// Receives the transport's reports and passes them to the engine while it is
/// attached. Detaching takes the same lock, so once detach() returns no report
/// can reach the engine.
///
class network_engine::sink : public transport_sink
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Constructor
    explicit sink ( network_engine *engine ) : engine_(engine) {}

    /// @brief Stop passing reports to the engine
    void detach ()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        engine_ = nullptr;
    }

    /// @brief The transport's network is up
    void transport_opened () noexcept override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if ( engine_ ) engine_->on_opened();
    }

    /// @brief The transport's network is down
    void transport_closed () noexcept override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if ( engine_ ) engine_->on_closed();
    }

    /// @brief A frame arrived
    void transport_received ( const uint8_t *data, size_t len ) noexcept override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if ( engine_ ) engine_->on_received(data, len);
    }

    /// @brief The transport reported an error
    void transport_error ( int code, const std::string &what ) noexcept override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if ( engine_ ) engine_->on_error(code, what);
    }

    private:
    //-------------------------------------------------------------------------

    std::mutex       mutex_;            ///< protects engine_
    network_engine  *engine_;           ///< engine to report to, or null once detached
};

///-----------------------------------------------------------------------------
///
network_engine::network_engine
(
    notification &owner,                        ///< notification instance to share
    std::shared_ptr<prime::transport> trans     ///< application transport
)
: owner_(owner),
  transport_(std::move(trans)),
  auth_(transport_->authenticator()),
  settings_(transport_->settings()),
  node_id_(settings_.node_id.empty() ? random_node_id() : settings_.node_id)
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
    sink_ = std::make_shared<sink>(this);
    thread_ = std::thread(&network_engine::thread_entry, this);
    transport_access::attach(*transport_, sink_);
}

///-----------------------------------------------------------------------------
///
void network_engine::stop
()
{
    if ( sink_ )
    {
        transport_access::detach(*transport_);
        sink_->detach();
    }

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
const std::shared_ptr<prime::transport>& network_engine::transport
()
const noexcept
{
    return transport_;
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
void network_engine::shared_delivered
(
    const package &pkg              ///< package just delivered on a shared carrier
)
{
    const pkg_header &hdr = pkg.header();

    // Only packages published here are sent; received ones came from the network
    if ( hdr.origin != node_id_ || hdr.has(pkg_flag::SYNC_REPLY) )
        return;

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
        events_.emplace_back("transport_opened", value::map_t{ { "encrypted", value(transport_->encrypted()) } });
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

        {
            std::unique_lock<std::mutex> lock(mutex_);

            wake_.wait_for(lock, WAKE_INTERVAL, [this]
            {
                return stopping_ || flush_ || !inbound_.empty() || !outbound_.empty() || !events_.empty();
            });

            if ( stopping_ )
                return;

            inbound.swap(inbound_);
            outbound.swap(outbound_);
            events.swap(events_);
            is_open = open_;
            flush   = flush_;
            flush_  = false;
        }

        // Nothing below holds the engine lock, so calls into the notification instance are safe

        for ( auto &ev : events )
            owner_.publish_status(ev.first, std::move(ev.second));

        for ( const auto &bytes : inbound )
            handle_frame(bytes);

        for ( auto &pkg : outbound )
            queue_offline(std::move(pkg));          // keeps order with anything already waiting

        if ( is_open && (flush || !offline_.empty()) )
            flush_offline();

        const uint64_t now = owner_.clock_now();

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
            owner_.publish_status(ev.first, std::move(ev.second));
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

    // A node never accepts its own packages back
    if ( hdr.origin == node_id_ )
        return;

    if ( seen_before(hdr, owner_.clock_now()) )
    {
        post_event("dropped", value::map_t{ { "reason", value("duplicate") }, { "carrier", value(hdr.carrier) } });
        return;
    }

    if ( hdr.carrier == LINK_CARRIER )
        return;     // start-up protocol (phase 4)

    // Replies addressed to another node are for that node only
    if ( !to.empty() && to != node_id_ )
        return;

    if ( !owner_.carrier_shared(hdr.carrier) )
    {
        post_event("dropped", value::map_t{ { "reason", value("not_shared") }, { "carrier", value(hdr.carrier) } });
        return;
    }

    note_timestamp(hdr.carrier, hdr.timestamp_us);
    owner_.dispatch_package(pkg);
}

///-----------------------------------------------------------------------------
///
bool network_engine::send_package
(
    const package &pkg              ///< package to send
)
{
    const pkg_header &hdr = pkg.header();
    value envelope;

    if ( !frame::envelope(pkg, std::string(), envelope) )
    {
        post_event("send_failed", value::map_t{ { "reason", value("no_codec") },
                                                { "carrier", value(hdr.carrier) }, { "topic", value(hdr.topic) } });
        return true;    // nothing to retry
    }

    std::vector<uint8_t> bytes;

    if ( !frame::encode(envelope, settings_.encoding, auth_.get(), bytes) )
    {
        post_event("send_failed", value::map_t{ { "reason", value("auth_refused") },
                                                { "carrier", value(hdr.carrier) }, { "topic", value(hdr.topic) } });
        return true;
    }

    if ( bytes.size() > transport_->max_frame_size() )
    {
        post_event("send_failed", value::map_t{ { "reason", value("too_large") },
                                                { "carrier", value(hdr.carrier) }, { "topic", value(hdr.topic) } });
        return true;
    }

    return transport_->send(bytes.data(), bytes.size());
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
    uint64_t now                    ///< current time
)
{
    return !seen_.emplace(package_key{hdr.origin, hdr.run, hdr.id}, now).second;
}

///-----------------------------------------------------------------------------
///
void network_engine::prune_seen
(
    uint64_t now                    ///< current time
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
