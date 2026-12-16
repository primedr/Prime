/// @copyright Copyright 2026 Stephen McCauley
///
/// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
/// documentation files (the "Software"), to deal in the Software without restriction, including without limitation
/// the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
/// to permit persons to whom the Software is furnished to do so, subject to the following conditions:
///
/// The above copyright notice and this permission notice shall be included in all copies or substantial portions
/// of the Software.
///
/// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
/// INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
/// PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
/// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
/// AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
/// WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

// Authenticators: keeping other stores' frames out.
//
// An authenticator is attached to a transport. Every frame it sends carries a
// code, and every frame it receives must carry a code it accepts; anything else
// is dropped and reported as "dropped" with reason auth_failed. It does not
// encrypt anything: that is the transport's job.
//
//   1. shared_tag_authenticator, the basic example from the user guide: every
//      frame carries the same fixed tag. It only stops networks being mixed up
//      by accident, since anyone who sees one frame can copy the tag.
//   2. prime::hmac_authenticator: the code depends on each frame's contents and
//      a token the stores share, so it can't be copied onto other frames. A
//      store with the wrong token can neither send nor receive.

#include "prime_notification.h"
#include "prime_loopback.h"
#include "prime_hmac_authenticator.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

///-----------------------------------------------------------------------------
/// @brief   A basic authenticator: a fixed shared tag (illustrative only, NOT secure).
///
class shared_tag_authenticator : public prime::authenticator
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Constructor
    explicit shared_tag_authenticator ( std::array<uint8_t, 8> tag ) : tag_(tag) {}

    /// @brief Every frame carries the tag
    size_t code_size () const noexcept override { return tag_.size(); }

    /// @brief Append the tag, whatever the frame holds
    bool sign ( const uint8_t *, size_t, uint8_t *code ) noexcept override
    {
        std::copy(tag_.begin(), tag_.end(), code);
        return true;
    }

    /// @brief Accept a frame carrying the tag
    bool verify ( const uint8_t *, size_t, const uint8_t *code ) noexcept override
    {
        return std::equal(tag_.begin(), tag_.end(), code);
    }

    private:
    //-------------------------------------------------------------------------

    std::array<uint8_t, 8> tag_;    ///< the shared tag
};

namespace
{

std::mutex cout_mtx;    ///< serialises console output across Prime's threads

/// @brief Convenience RAII guard that locks cout_mtx.
///
struct cout_lock
{
    std::lock_guard<std::mutex> lock_;  ///< held for the lifetime of this guard
    cout_lock() : lock_(cout_mtx) {}
};

/// @brief Poll a condition until it holds or the timeout passes.
///
template <typename Predicate>
bool wait_until ( Predicate &&pred, std::chrono::milliseconds timeout = std::chrono::seconds(5) )
{
    const auto start = std::chrono::steady_clock::now();

    while ( std::chrono::steady_clock::now() - start < timeout )
    {
        if ( pred() )
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    return false;
}

/// @brief One store with an authenticator on its transport.
///
struct store : public prime::receiver
{
    /// @brief Register the shared carrier, attach the authenticator and join the network.
    store ( const std::string &name, const std::shared_ptr<prime::loopback_hub> &hub,
            std::shared_ptr<prime::authenticator> auth )
    : name_(name)
    {
        pn.carrier_register("chat", prime::carrier_options{true});
        pn.history_active("chat");

        pn.bind("chat", "message", prime::make_handle(&store::on_package, *this));

        net = hub->connect();
        net->settings().node_id             = name;
        net->settings().discovery_window_us = 300'000;  // short for the example (default 2 s)
        net->authenticator(std::move(auth));            // before registering the transport

        pn.transport_register(net);

        pn.bind("prime.status", "dropped",       prime::make_handle(&store::on_dropped, *this));
        pn.bind("prime.status", "sync_finished", prime::make_handle(&store::on_synced,  *this));

        net->open();
    }

    /// @brief Unbind before the members go, then leave the network.
    ~store ()
    {
        unbind_all();
        pn.transport_unregister(net);
    }

    /// @brief A message on the shared carrier.
    void on_package ( const prime::package &pkg )
    {
        cout_lock guard;
        std::cout << "  [" << name_ << "] message " << pkg.content<int>() << " from " << pkg.header().origin << "\n";

        if ( pkg.header().origin != name_ )
            ++received;
    }

    /// @brief A frame this store refused.
    void on_dropped ( const prime::package &pkg )
    {
        const prime::value *reason = pkg.content<prime::value>().find("reason");
        const std::string why = reason ? reason->as_string() : std::string("?");

        if ( why == "auth_failed" )
            ++auth_failed;

        cout_lock guard;
        std::cout << "  [" << name_ << "] dropped a frame: " << why << "\n";
    }

    /// @brief The shared carrier has synchronised.
    void on_synced ( const prime::package & )
    {
        synced = true;
    }

    std::string                                 name_;              ///< store name, also its node id
    prime::notification                         pn;                 ///< the store
    std::shared_ptr<prime::loopback_transport>  net;                ///< its transport
    std::atomic<int>                            received{0};        ///< messages from other stores
    std::atomic<int>                            auth_failed{0};     ///< frames refused by the authenticator
    std::atomic<bool>                           synced{false};      ///< "chat" has synchronised
};

///-----------------------------------------------------------------------------
/// The scenario; the stores are gone by the time it returns.
///
bool run
()
{
    bool passed = true;

    // ─────────────────────────────────────────────────────────────────────────
    // 1. Two stores with the same fixed tag exchange messages.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── shared tag (basic, not secure) ────────────────────────────\n\n";
    {
        const std::array<uint8_t, 8> tag{ 'p', 'r', 'i', 'm', 'e', '-', 'e', 'x' };

        auto hub = prime::loopback_hub::create();
        store a("tag-a", hub, std::make_shared<shared_tag_authenticator>(tag));
        store b("tag-b", hub, std::make_shared<shared_tag_authenticator>(tag));
        passed = wait_until([&]{ return a.synced && b.synced; }) && passed;

        a.pn.forward("chat", "message", 1);
        b.pn.forward("chat", "message", 2);
        passed = wait_until([&]{ return a.received == 1 && b.received == 1; }) && passed;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // ─────────────────────────────────────────────────────────────────────────
    // 2. HMAC with a shared token. Two stores share it; a third has another
    //    token and is shut out in both directions.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "\n── hmac_authenticator ────────────────────────────────────────\n\n";
    {
        // A real token is long and random, kept out of source code and logs.
        // Each authenticator derives its key once (about 0.3 s, by design).
        const std::string token = "example token: use a long random secret in real use";

        auto hub = prime::loopback_hub::create();
        store c("hmac-c", hub, std::make_shared<prime::hmac_authenticator>(token));
        store d("hmac-d", hub, std::make_shared<prime::hmac_authenticator>(token));
        store e("hmac-e", hub, std::make_shared<prime::hmac_authenticator>("a different token"));
        passed = wait_until([&]{ return c.synced && d.synced && e.synced; }) && passed;

        c.pn.forward("chat", "message", 3);
        e.pn.forward("chat", "message", 666);
        passed = wait_until([&]{ return d.received == 1; }) && passed;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        {
            cout_lock guard;
            std::cout << "\n  hmac-d accepted " << d.received << " message(s), refused " << d.auth_failed << " frame(s)\n"
                      << "  hmac-e accepted " << e.received << " message(s), refused " << e.auth_failed << " frame(s)\n"
                      << "  hmac-e knows " << e.net->peers().size() << " peer(s)\n";
        }

        passed = passed && d.received == 1 && d.auth_failed > 0
                        && e.received == 0 && e.auth_failed > 0 && e.net->peers().empty()
                        && d.pn.history_last("chat", "message")->content<int>() == 3;
    }

    return passed;
}

}

///-----------------------------------------------------------------------------
///
int main
()
{
    std::cout << "prime::notification network example (authenticators)\n\n";

    const bool passed = run();

    std::cout << "\n── done ──────────────────────────────────────────────────────\n";
    std::cout << (passed ? "\n>>> TEST PASSED\n" : "\n>>> TEST FAILED\n");

    return passed ? 0 : 1;
}
