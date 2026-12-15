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

#include "prime_remote_transport.h"
#include "prime_network_engine.h"

#ifndef PRIME_NETWORKING
#define PRIME_NETWORKING 1      // sharing is built in unless the build turns it off
#endif

using namespace prime;

///-----------------------------------------------------------------------------
///
remote_transport::remote_transport
()
{
}

///-----------------------------------------------------------------------------
/// Normally already detached: a registered transport is kept alive by its
/// notification instance, which detaches it when unregistering or when destroyed.
///
remote_transport::~remote_transport
()
{
    detach();
}

///-----------------------------------------------------------------------------
///
transport_settings& remote_transport::settings
()
noexcept
{
    return settings_;
}

///-----------------------------------------------------------------------------
///
const transport_settings& remote_transport::settings
()
const noexcept
{
    return settings_;
}

///-----------------------------------------------------------------------------
///
void remote_transport::authenticator
(
    std::shared_ptr<prime::authenticator> auth  ///< authenticator to attach, or nullptr for none
)
noexcept
{
    auth_ = std::move(auth);
}

///-----------------------------------------------------------------------------
///
std::shared_ptr<prime::authenticator> remote_transport::authenticator
()
const noexcept
{
    return auth_;
}

///-----------------------------------------------------------------------------
///
std::vector<peer_info> remote_transport::peers
()
const
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    return engine_ ? engine_->peers() : std::vector<peer_info>();
}

///-----------------------------------------------------------------------------
///
std::string remote_transport::node_id
()
const
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    return engine_ ? engine_->node_id() : std::string();
}

///-----------------------------------------------------------------------------
///
bool remote_transport::ordered
()
const noexcept
{
    return true;
}

///-----------------------------------------------------------------------------
///
bool remote_transport::attach
(
    delivery_target &target     ///< notification instance to deliver into and share
)
{
#if PRIME_NETWORKING
    if ( !settings_.valid() )
        return false;

    std::lock_guard<std::mutex> lock(engine_mutex_);

    if ( engine_ )
        return false;           // already attached

    target_.store(&target, std::memory_order_release);
    engine_ = std::make_shared<detail::network_engine>(target, *this);
    engine_->start();
    return true;
#else
    (void)target;
    return false;
#endif
}

///-----------------------------------------------------------------------------
/// The engine is taken out under the lock and stopped outside it. The target
/// stays set, so a publish already under way still delivers locally.
///
void remote_transport::detach
()
{
    std::shared_ptr<detail::network_engine> engine;

    {
        std::lock_guard<std::mutex> lock(engine_mutex_);
        engine.swap(engine_);
    }

    if ( engine )
        engine->stop();
}

///-----------------------------------------------------------------------------
///
package remote_transport::prepare
(
    const package &pkg,         ///< package being published here
    bool &shared                ///< receives whether it goes to the network
)
{
    shared = false;

    delivery_target *target = target_.load(std::memory_order_acquire);

    if ( !target || !target->carrier_shared(pkg.header().carrier) )
        return pkg;

    std::shared_ptr<detail::network_engine> engine;
    {
        std::lock_guard<std::mutex> lock(engine_mutex_);
        engine = engine_;
    }

    if ( !engine )
        return pkg;             // detached: local delivery only

    package stamped(pkg);
    engine->stamp(stamped.header_mutable());
    shared = true;
    return stamped;
}

///-----------------------------------------------------------------------------
///
bool remote_transport::forward
(
    const package &pkg          ///< package being published here
)
{
    bool shared = false;
    const package out = prepare(pkg, shared);

    delivery_target *target = target_.load(std::memory_order_acquire);
    const bool delivered = target ? target->deliver_now(out) : false;

    if ( shared )
    {
        std::lock_guard<std::mutex> lock(engine_mutex_);
        if ( engine_ ) engine_->send_later(out);
    }

    return delivered;
}

///-----------------------------------------------------------------------------
///
bool remote_transport::dispatch
(
    const package &pkg          ///< package being published here
)
{
    bool shared = false;
    const package out = prepare(pkg, shared);

    delivery_target *target = target_.load(std::memory_order_acquire);
    const bool queued = target ? target->deliver_queued(out) : false;

    if ( shared )
    {
        std::lock_guard<std::mutex> lock(engine_mutex_);
        if ( engine_ ) engine_->send_later(out);
    }

    return queued;
}

///-----------------------------------------------------------------------------
///
void remote_transport::opened
()
noexcept
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    if ( engine_ ) engine_->on_opened();
}

///-----------------------------------------------------------------------------
///
void remote_transport::closed
()
noexcept
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    if ( engine_ ) engine_->on_closed();
}

///-----------------------------------------------------------------------------
///
void remote_transport::received
(
    const uint8_t *data,        ///< frame bytes
    size_t len                  ///< frame length
)
noexcept
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    if ( engine_ ) engine_->on_received(data, len);
}

///-----------------------------------------------------------------------------
///
void remote_transport::error
(
    int code,                   ///< transport-defined error code
    const std::string &what     ///< description
)
noexcept
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    if ( engine_ ) engine_->on_error(code, what);
}
