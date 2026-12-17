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

// Helpers shared by the network tests: a hand-driven transport, receivers that
// record what they see, a store joined to a loopback hub, and frame builders.

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "prime_notification.h"
#include "prime_loopback.h"
#include "prime_frame.h"

namespace net_test {

using namespace prime;

/// Poll a condition until it holds or the timeout passes
template <typename Predicate>
inline bool wait_until(Predicate&& pred, std::chrono::milliseconds timeout = std::chrono::seconds(5))
{
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < timeout)
    {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

/// Short start-up timings so tests run quickly
inline void fast(transport_settings& s)
{
    s.discovery_window_us = 150'000;
    s.heartbeat_us        = 100'000;
    s.peer_timeout_us     = 2'000'000;
    s.sync_timeout_us     = 1'000'000;
}

/// A prime.link message as seen on the wire
struct link_message {
    std::string topic;
    std::string from;
    std::string to;
    value       payload;
};

/// A remote transport the test drives by hand: frames sent are captured (data and
/// prime.link separately), frames can be injected as if from the network
class probe_transport : public remote_transport {
public:
    probe_transport() { fast(settings()); }

    bool send(const uint8_t* data, size_t len) noexcept override {
        std::lock_guard<std::mutex> lock(mtx);
        if (!accept) return false;

        value env;
        package pkg;
        std::string to;
        auto auth = authenticator();
        if (detail::frame::decode(data, len, auth.get(), decode_limits{}, env) == detail::frame_status::OK &&
            detail::frame::open(env, pkg, to) == detail::frame_status::OK &&
            pkg.header().carrier == "prime.link")
        {
            links.push_back(link_message{pkg.header().topic, pkg.header().origin, to,
                                         pkg.is_empty() ? value() : pkg.content<value>()});
            return true;
        }

        sent.emplace_back(data, data + len);
        return true;
    }
    size_t max_frame_size() const noexcept override { return 65536; }
    bool   encrypted() const noexcept override { return false; }

    void open()  { opened(); }
    void close() { closed(); }
    void inject(const std::vector<uint8_t>& frame) { received(frame.data(), frame.size()); }

    /// Data frames sent (prime.link messages are not counted)
    size_t sent_count() { std::lock_guard<std::mutex> lock(mtx); return sent.size(); }
    /// prime.link messages sent with the given topic
    std::vector<link_message> links_named(const std::string& topic) {
        std::lock_guard<std::mutex> lock(mtx);
        std::vector<link_message> out;
        for (const auto& m : links) if (m.topic == topic) out.push_back(m);
        return out;
    }
    /// Packages carried by the data frames sent
    std::vector<package> sent_packages() {
        std::lock_guard<std::mutex> lock(mtx);
        std::vector<package> out;
        for (const auto& bytes : sent) {
            value env; package pkg; std::string to;
            if (detail::frame::decode(bytes.data(), bytes.size(), nullptr, {}, env) == detail::frame_status::OK &&
                detail::frame::open(env, pkg, to) == detail::frame_status::OK)
                out.push_back(pkg);
        }
        return out;
    }

    std::mutex mtx;
    std::vector<std::vector<uint8_t>> sent;
    std::vector<link_message> links;
    bool accept = true;
};

/// Collects the payloads a receiver sees, with their late flags and origins.
/// A prime::receiver, so its bindings go when it does, whichever is destroyed first.
struct inbox : public receiver {
    std::mutex mtx;
    std::vector<int> values;
    std::vector<bool> late;
    std::vector<std::string> origins;

    // Unbind before the members go: ~receiver runs only after they are destroyed
    ~inbox() { unbind_all(); }

    void on(const package& pkg) {
        std::lock_guard<std::mutex> lock(mtx);
        values.push_back(pkg.is_empty() ? -1 : pkg.content<int>());
        late.push_back(pkg.header().has(pkg_flag::LATE));
        origins.push_back(pkg.header().origin);
    }
    size_t count() { std::lock_guard<std::mutex> lock(mtx); return values.size(); }
    std::vector<int> snapshot() { std::lock_guard<std::mutex> lock(mtx); return values; }
};

/// Counts prime.status events by topic, keeping the last payload of each.
/// A prime::receiver, so its bindings go when it does, whichever is destroyed first.
struct status_log : public receiver {
    std::mutex mtx;
    std::map<std::string, int> counts;
    std::map<std::string, value> last;
    std::map<std::string, std::vector<value>> all;     // every event's details, in order

    // Unbind before the members go: ~receiver runs only after they are destroyed
    ~status_log() { unbind_all(); }

    void watch(notification& n, const std::string& topic) {
        n.bind("prime.status", topic, make_handle(&status_log::on, *this));
    }
    void on(const package& pkg) {
        std::lock_guard<std::mutex> lock(mtx);
        ++counts[pkg.header().topic];
        last[pkg.header().topic] = pkg.content<value>();
        all[pkg.header().topic].push_back(pkg.content<value>());
    }
    int count(const std::string& topic) { std::lock_guard<std::mutex> lock(mtx); return counts[topic]; }
    std::string text(const std::string& topic, const std::string& key) {
        std::lock_guard<std::mutex> lock(mtx);
        const value* r = last[topic].find(key);
        return (r && r->is_string()) ? r->as_string() : std::string();
    }
    int64_t number(const std::string& topic, const std::string& key) {
        std::lock_guard<std::mutex> lock(mtx);
        const value* r = last[topic].find(key);
        return (r && r->is_int()) ? r->as_int() : -1;
    }
    std::string reason(const std::string& topic) { return text(topic, "reason"); }
    /// True if any event on the topic had the given text field
    bool any(const std::string& topic, const std::string& key, const std::string& text) {
        std::lock_guard<std::mutex> lock(mtx);
        for (const auto& v : all[topic]) {
            const value* f = v.find(key);
            if (f && f->is_string() && f->as_string() == text) return true;
        }
        return false;
    }
};

/// Encode an envelope (optionally addressed and flagged) as a frame
inline std::vector<uint8_t> encode_package(const package& pkg, const std::string& to = {}, uint8_t flags = 0,
                                           frame_encoding enc = frame_encoding::CBOR, authenticator* auth = nullptr)
{
    value env;
    REQUIRE(detail::frame::envelope(pkg, to, env));
    if (flags) env["f"] = static_cast<int>(flags);
    std::vector<uint8_t> bytes;
    REQUIRE(detail::frame::encode(env, enc, auth, bytes));
    return bytes;
}

/// Build a data frame the way a remote store would send it
inline std::vector<uint8_t> make_frame(const std::string& car, const std::string& top, uint64_t ts, int payload,
                                       const std::string& origin = "remote-node", uint64_t id = 1,
                                       frame_encoding enc = frame_encoding::CBOR, authenticator* auth = nullptr,
                                       const std::string& to = {}, uint8_t flags = 0)
{
    pkg_header hdr(timestamp_format(ts), delivery::DISPATCH, delivery::DISPATCH, top, car);
    hdr.timestamp_us = ts;
    hdr.origin = origin;
    hdr.run = 77;
    hdr.id = id;
    return encode_package(package(hdr, payload), to, flags, enc, auth);
}

/// Build a prime.link message from a pretend peer
inline std::vector<uint8_t> make_link(const std::string& topic, const std::string& from, value payload,
                                      const std::string& to = {})
{
    static std::atomic<uint64_t> next_id{1};
    const uint64_t now = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    pkg_header hdr(timestamp_format(now), delivery::DISPATCH, delivery::DISPATCH, topic, "prime.link");
    hdr.timestamp_us = now;
    hdr.origin = from;
    hdr.run = 99;
    hdr.id = next_id++;
    return encode_package(package(hdr, std::move(payload)), to);
}

/// A store with a "game" carrier keeping all history (shared unless asked otherwise), joined to a hub
struct store {
    notification n;
    std::shared_ptr<loopback_transport> net;
    inbox received;
    status_log status;

    store(const std::shared_ptr<loopback_hub>& hub, const std::string& node_id,
          frame_encoding enc = frame_encoding::CBOR, std::shared_ptr<authenticator> auth = nullptr,
          bool share_game = true, bool source = false) {
        n.carrier_register("game", carrier_options{share_game});
        n.carrier_register("ui");
        n.history_active("game", true);
        n.history_limit("game", 0);
        n.bind("game", "t", make_handle(&inbox::on, received));
        net = hub->connect();
        net->settings().node_id = node_id;
        net->settings().encoding = enc;
        net->settings().source = source;
        fast(net->settings());
        net->authenticator(std::move(auth));
        REQUIRE(n.transport_register(net));
        for (const char* topic : {"sync_started", "sync_finished", "peer_joined", "peer_left", "peer_dropped",
                                  "discovery_finished", "dropped"})
            status.watch(n, topic);
        net->open();
    }
    ~store() { n.transport_unregister(net); }

    /// Shared carriers have synchronised at least this many times
    bool synced(int times = 1) { return status.count("sync_finished") >= times; }
    /// Start time of a known peer, or 0 if it isn't known
    uint64_t peer_start(const std::string& node) {
        for (const auto& p : net->peers()) if (p.node == node) return p.start_us;
        return 0;
    }
    /// Node ids of the peers this store knows
    std::vector<std::string> peer_ids() {
        std::vector<std::string> ids;
        for (const auto& p : net->peers()) ids.push_back(p.node);
        return ids;
    }
};

/// Wait until every store has synchronised its shared carriers
template <typename... Stores>
inline bool all_synced(Stores&... stores)
{
    return wait_until([&]{ return (stores.synced() && ...); });
}

} // namespace net_test
