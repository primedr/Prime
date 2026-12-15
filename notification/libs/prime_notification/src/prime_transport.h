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
#include "prime_value.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief   What a notification instance offers its transport.
///
/// A notification instance gives its current transport this interface when the
/// transport is registered. Through it the transport delivers packages into the
/// instance's carriers, and finds out what it needs to know about them, without
/// any other access to the notification instance.
///
class delivery_target
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Destructor
    virtual ~delivery_target () = default;

    /// @brief Deliver a package into its carrier now, in the calling thread; false if the carrier doesn't exist
    virtual bool deliver_now ( const package &pkg ) = 0;
    /// @brief Queue a package for delivery on its carrier's thread
    virtual bool deliver_queued ( const package &pkg ) = 0;
    /// @brief True if the carrier exists and is registered as shared
    virtual bool carrier_shared ( const std::string &car ) = 0;
    /// @brief Names of the carriers registered as shared
    virtual std::vector<std::string> shared_carriers () = 0;
    /// @brief Last package in the history of every topic on a carrier (empty if it has none)
    virtual package_list history_last ( const std::string &car ) = 0;
    /// @brief Current time from the registered timestamper, in microseconds since the Unix epoch
    virtual uint64_t now_us () = 0;
    /// @brief Publish an event on the local prime.status carrier
    virtual void publish_status ( const std::string &top, value details ) = 0;
};

///-----------------------------------------------------------------------------
/// @brief   How published packages reach their receivers.
///
/// Every package a notification instance publishes goes through its current
/// transport. The default is local_transport, which delivers locally exactly as
/// Prime always has. A remote_transport, registered with
/// notification::transport_register, delivers locally and also shares packages
/// with other stores.
///
class transport
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Destructor
    virtual ~transport () = default;

    /// @brief Called when the transport is registered; return false to refuse
    virtual bool attach ( delivery_target &target ) = 0;
    /// @brief Called when the transport is unregistered (or the notification instance is destroyed)
    virtual void detach () = 0;
    /// @brief Deliver a package now, in the calling thread
    virtual bool forward ( const package &pkg ) = 0;
    /// @brief Deliver a package later, on its carrier's thread
    virtual bool dispatch ( const package &pkg ) = 0;
};

///-----------------------------------------------------------------------------
/// @brief   The default transport: local delivery only, as Prime has always done.
///
class local_transport final : public transport
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Remember where to deliver
    bool attach ( delivery_target &target ) override;
    /// @brief Nothing to stop
    void detach () override;
    /// @brief Deliver into the carrier now
    bool forward ( const package &pkg ) override;
    /// @brief Queue for the carrier's thread
    bool dispatch ( const package &pkg ) override;

    private:
    //-------------------------------------------------------------------------

    std::atomic<delivery_target*> target_{nullptr};     ///< where packages are delivered
};

}
