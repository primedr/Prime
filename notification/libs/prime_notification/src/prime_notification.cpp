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

#include "prime_notification.h"

#include <random>

using namespace prime;

std::shared_ptr<notification> notification::def_instance;

namespace
{

std::atomic<uint64_t> next_package_id{1};   ///< package ids are unique within this process run

///-----------------------------------------------------------------------------
/// Random value chosen once per process start, so (origin, run, id) stays unique across restarts.
///
uint64_t process_run
()
{
    static const uint64_t run = []
    {
        std::random_device rd;
        return (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
    }();

    return run;
}

}

///-----------------------------------------------------------------------------
///
notification::notification
()
: thread_shutdown(false)
{
    if ( !carrier_mtx )
    {
        carrier_mtx = std::unique_ptr<std::recursive_mutex>(new std::recursive_mutex());
    }
    
    std::unique_lock<std::recursive_mutex> block(*carrier_mtx);
    
    if ( !carriers )
    {
        carriers = std::unique_ptr<carrier_map>(new carrier_map());
    }
    
    timestamper_unregister();   // start with the system clock
    
    local_ = std::make_shared<local_transport>();
    local_->attach(*this);
    std::atomic_store(&transport_, local_);   // start with local delivery
    
    thread = std::make_unique<std::thread>([this] { thread_entry(); });
}

///-----------------------------------------------------------------------------
///
notification::~notification
()
{
    active_.store(false, std::memory_order_release);   // must be first

    // Tell connections this instance is going; waits for any unbind already in progress
    {
        std::unique_lock<std::shared_mutex> lock(lifeline_->mutex);
        lifeline_->alive = false;
    }

    // Detach a registered transport (stopping any sharing) before carriers go away
    {
        std::shared_ptr<transport> current = current_transport();
        if ( current != local_ ) transport_unregister(current);
    }
    
    // Unregister all carriers (this calls their destructors, which set active_=false)
    {
        std::unique_lock<std::recursive_mutex> lock(*carrier_mtx);

        while (!carriers->empty())
        {
            auto it = carriers->begin();

            carrier_unregister(it->first);   // this destroys the carrier → ~carrier() runs → active_=false
        }
    }

    // Now safe to destroy everything else

    thread_shutdown = true;
    dispatch_queue.shutdown();
    dispatch_queue.clear();
    
    if (thread && thread->joinable())
        thread->join();
    
    if (log_file.is_open())
        log_file.close();
    
    carriers->clear();
}

///-----------------------------------------------------------------------------
///
bool notification::carrier_available
(
    const std::string &car      ///< carrier name
)
{
    return carriers->find(car) != carriers->end();
}

///-----------------------------------------------------------------------------
///
std::vector<std::string> notification::carrier_list
( )
{
    std::vector<std::string> list;

    for ( const auto& car : *carriers )
    {
        list.push_back(car.first);
    }

    return list;
}

///-----------------------------------------------------------------------------
///
binding_id notification::bind
(
    const std::string               &car,     ///< carrier name
    const std::string               &top,     ///< topic name
    handle<void(const package&)>    &&h        ///< handle object
)
{
    std::unique_lock<std::recursive_mutex> block(*carrier_mtx);
    
    carrier_register(car);
    
    auto ritr = carriers->find(car);
    
    if (ritr == carriers->end() || !h.cb_)
    {
        return invalid_callback_id;
    }
    
    binding_id id = ritr->second->bind(top, std::move(h.cb_));
    
    if (id == invalid_callback_id)
    {
        return id;
    }
    
    // RAII only for receiver objects

    receiver* rcv = nullptr;

    if (h.owner_.has_value())
    {
        if (auto* p = prime::any_cast<receiver*>(&h.owner_))
            rcv = *p;
    }

    if (rcv)
    {
        rcv->connections_.emplace_back( scoped_connection(connection(this, car, top, id)) );
    }
    
    // Tracking for unbind_all(&obj) — works for both tracked and untracked.
    //
    // owner_ can contain three distinct types depending on the make_handle path:
    //   receiver*   — tracked object (make_handle with Obj : receiver), set in prime_notification.h
    //   const void* — untracked object, set in make_handle_impl::create in prime_handle.h
    //   nullptr     — free function / lambda (no owner)

    const void* owner_key = nullptr;

    if (h.owner_.has_value())
    {
        if (auto* p = prime::any_cast<receiver*>(&h.owner_))
            owner_key = static_cast<const void*>(*p);
        else if (auto* p = prime::any_cast<const void*>(&h.owner_))
            owner_key = *p;
    }

    if (owner_key)
    {
        std::lock_guard<std::mutex> lock(receiver_mutex_);
        receiver_bindings_[owner_key].emplace_back(car, top, id);
    }
    
    return id;
}

///-----------------------------------------------------------------------------
///
bool notification::bind_valid
(
    const std::string &car,         ///< carrier name
    const std::string &top,         ///< topic name
    const binding_id &cid          ///< reference to the callback ID
)
{
    carrier_map::iterator ritr = carriers->find(car);

    if ( ritr != carriers->end() )
    {
        std::unique_lock<std::recursive_mutex> block(*carrier_mtx);

        bool status = ritr->second->bind_valid(top, cid);

        return status;
    }

    return false;
}

///-----------------------------------------------------------------------------
///
void notification::unbind
(
    const std::string &car,     ///< carrier name
    const std::string &top,     ///< topic name
    binding_id &cid            ///< reference to a carrier callback ID iterator
)
{
    if (!active_.load(std::memory_order_acquire))
    {
        return;
    }
    
    try
    {
        std::lock_guard<std::recursive_mutex> block(*carrier_mtx);
        
        carrier_map::iterator ritr = carriers->find(car);
        
        if (ritr == carriers->end())
        {
            return;   // carrier already gone - silent (shutdown case)
        }
        
        if (!ritr->second->active_.load(std::memory_order_acquire))    // Extra safety: check carrier active
        {
            return;
        }
        
        ritr->second->unbind(top, cid);
    }
    catch (const std::exception& e)
    {
        return;
    }
    catch (...)
    {
        return;
    }
}

///-----------------------------------------------------------------------------
///
void notification::unbind_all
(
    const void *owner    ///< pointer to the owner object
)
{
    if (!owner) return;

    // Take the owner's bindings out under receiver_mutex_, then unbind without it:
    // bind() takes the carrier lock before receiver_mutex_, so holding
    // receiver_mutex_ while unbind() takes the carrier lock could deadlock
    std::vector<std::tuple<std::string, std::string, binding_id>> bindings;
    {
        std::lock_guard<std::mutex> lock(receiver_mutex_);

        auto it = receiver_bindings_.find(owner);
        if (it == receiver_bindings_.end()) return;

        bindings = std::move(it->second);
        receiver_bindings_.erase(it);
    }

    for (auto& entry : bindings)
    {
        auto [c, t, id] = entry;
        binding_id temp = id;
        unbind(c, t, temp);
    }
}

///-----------------------------------------------------------------------------
///
bool notification::forward
(
    const std::string &car,      ///< carrier name
    const std::string &top,      ///< topic name
    delivery del                 ///< response mechanism being requested
)
{
    // create a notification pkg_content

    package pkg(stamp_header(delivery::FORWARD, del, top, car));

    // push to the carrier

    return current_transport()->forward(pkg);
}

///-----------------------------------------------------------------------------
///
bool notification::dispatch
(
    const std::string &car,     ///< carrier name
    const std::string &top,     ///< topic name
    delivery del                ///< response mechanism being requested
)
{
    // create a notification pkg_content

    package pkg(stamp_header(delivery::DISPATCH, del, top, car));

    // push to the notification queue

    return current_transport()->dispatch(pkg);
}

///-----------------------------------------------------------------------------
///
void notification::history_active
(
    const std::string  &car,    ///< carrier name
    bool               active   ///< true = enable history, false = disable
)
{
    std::unique_lock<std::recursive_mutex> lock(*carrier_mtx);

    auto itr = carriers->find(car);
    
    if (itr != carriers->end())
    {
        itr->second->history(active);
    }
}

///-----------------------------------------------------------------------------
///
void notification::history_limit
(
    const std::string &car, ///< carrier name
    size_t limit            ///< maximum history entries per topic (0 = unlimited)
)
{
    std::unique_lock<std::recursive_mutex> lock(*carrier_mtx);

    auto itr = carriers->find(car);
    
    if (itr != carriers->end())
    {
        itr->second->history_limit(limit);
    }
}

///-----------------------------------------------------------------------------
///
std::optional<package> notification::history_last
(
    const std::string &car,     ///< carrier name
    const std::string &top      ///< topic to retrieve
)
{
    carrier_map::iterator ritr = carriers->find(car);
    
    return ritr != carriers->end() ? ritr->second->history_last(top) : std::optional<package>();
}

///-----------------------------------------------------------------------------
/// Also what a remote transport offers peers synchronising this carrier, so it
/// may be called from the sharing thread: the carrier lock is taken.
///
package_list notification::history_last
(
    const std::string &car      ///< carrier name
)
{
    std::lock_guard<std::recursive_mutex> block(*carrier_mtx);

    carrier_map::iterator ritr = carriers->find(car);

    return ritr != carriers->end() ? ritr->second->history_last() : package_list();
}

///-----------------------------------------------------------------------------
///
package_list notification::history_list
(
    const std::string &car,     ///< carrier name
    const std::string &top      ///< topic to retrieve history for
)
{
    carrier_map::iterator ritr = carriers->find(car);
   
    return ritr != carriers->end() ? ritr->second->history_list(top) : package_list();
}

///-----------------------------------------------------------------------------
///
void notification::log_open
(
    const std::string           &car,   ///< The carrier to log
    const std::filesystem::path &pth,   ///< The file to log into
    bool                        state   ///< Enable or disable logging
)
{
    // If log file isn't already open/exist
    if(!log_file.is_open())
        log_file.open(pth, std::ofstream::out);

    //Enable or disable logging
    carriers->at(car)->logging(state);
}

///-----------------------------------------------------------------------------
///
void notification::log_close
(
)
{
    log_file.close();
}

///-----------------------------------------------------------------------------
///
bool notification::carrier_register
(
    const std::string &car,         ///< carrier name
    const carrier_options &opt      ///< options such as shared
)
{
    std::lock_guard<std::recursive_mutex> block(*carrier_mtx);

    carrier_map::iterator ritr = carriers->find(car);

    if ( ritr == carriers->end() )   // unavailable so add it
    {
        bool res;
        std::tie(std::ignore, res) = carriers->insert(carrier_pair(car, std::unique_ptr<carrier>(new carrier(car, log_file, opt))));

        return res;
    }

    return false;
}

///-----------------------------------------------------------------------------
///
bool notification::carrier_unregister
(
    const std::string &car      ///< carrier name
)
{
    std::lock_guard<std::recursive_mutex> block(*carrier_mtx);

    carrier_map::iterator ritr = carriers->find(car);

    if ( ritr == carriers->end() )
    {
        return true;
    }

    // remove the carrier

    carriers->erase(ritr);
 //   history_store.erase(car);

    return true;
}

///-----------------------------------------------------------------------------
///
void notification::thread_entry
()
{
    while ( !thread_shutdown )
    {
        dispatch_queue.wait();

        while ( !dispatch_queue.empty() && !thread_shutdown )
        {
            package pkg = dispatch_queue.front();

            // Wait for the carrier map rather than dropping the package already taken from the queue

            std::unique_lock<std::recursive_mutex> lock(*carrier_mtx);

            carrier_map::iterator ritr = carriers->find(pkg.header().carrier);

            if ( ritr != carriers->end() )
            {
                ritr->second->dispatch(pkg);
            }
        }
    }
}

///-----------------------------------------------------------------------------
///
void notification::timestamper_register
(
    std::shared_ptr<timestamper> ts     ///< time source for every package from now on
)
{
    if ( !ts )
    {
        timestamper_unregister();
        return;
    }

    std::lock_guard<std::mutex> lock(clock_mutex_);

    clocks_.push_back(ts);
    clock_.store(ts.get(), std::memory_order_release);
}

///-----------------------------------------------------------------------------
///
void notification::timestamper_unregister
()
{
    std::lock_guard<std::mutex> lock(clock_mutex_);

    clocks_.push_back(std::make_shared<system_timestamper>());
    clock_.store(clocks_.back().get(), std::memory_order_release);
}

///-----------------------------------------------------------------------------
///
uint64_t notification::next_timestamp
()
{
    const uint64_t now = clock_.load(std::memory_order_acquire)->now_us();
    uint64_t last = last_stamp_.load(std::memory_order_relaxed);
    uint64_t next;

    do
    {
        next = ( now > last ) ? now : last + 1;
    }
    while ( !last_stamp_.compare_exchange_weak(last, next, std::memory_order_relaxed) );

    return next;
}

///-----------------------------------------------------------------------------
///
pkg_header notification::stamp_header
(
    delivery org,               ///< original delivery method
    delivery dst,               ///< destination delivery method
    const std::string &top,     ///< topic name
    const std::string &car,     ///< carrier name
    size_t p_size               ///< payload size
)
{
    const uint64_t now = next_timestamp();

    pkg_header hdr(timestamp_format(now), org, dst, top, car, p_size);
    hdr.timestamp_us = now;
    hdr.run          = process_run();
    hdr.id           = next_package_id.fetch_add(1, std::memory_order_relaxed);

    return hdr;
}

///-----------------------------------------------------------------------------
///
bool notification::deliver_now
(
    const package &pkg          ///< package to deliver, header kept as is
)
{
    carrier_map::iterator ritr = carriers->find(pkg.header().carrier);

    if ( ritr == carriers->end() )
    {
        return false;
    }
    else if ( !ritr->second->active_.load(std::memory_order_acquire))
    {
        return false;
    }

    ritr->second->forward(pkg);

    return true;
}

///-----------------------------------------------------------------------------
///
bool notification::deliver_queued
(
    const package &pkg          ///< package to queue, header kept as is
)
{
    dispatch_queue.push(pkg);

    return true;
}

///-----------------------------------------------------------------------------
///
std::shared_ptr<transport> notification::current_transport
()
const
{
    return std::atomic_load(&transport_);
}

///-----------------------------------------------------------------------------
/// The transport is attached before it becomes current, so it is ready for the first package.
///
bool notification::transport_register
(
    std::shared_ptr<transport> trans    ///< transport every package goes through from now on
)
{
    if ( !trans )
        return false;

    std::lock_guard<std::mutex> lock(transport_mutex_);

    if ( current_transport() != local_ )
        return false;                   // version 1 takes one registered transport at a time

    carrier_register("prime.status");   // local carrier for sharing events

    if ( !trans->attach(*this) )
        return false;

    std::atomic_store(&transport_, std::move(trans));
    return true;
}

///-----------------------------------------------------------------------------
/// The local transport is put back first, so new packages stop reaching the old
/// transport before it is detached. A publish already in progress keeps its own
/// reference and finishes on the old transport.
///
bool notification::transport_unregister
(
    const std::shared_ptr<transport> &trans     ///< transport given to transport_register
)
{
    std::lock_guard<std::mutex> lock(transport_mutex_);

    if ( !trans || trans == local_ || current_transport() != trans )
        return false;

    std::atomic_store(&transport_, local_);
    trans->detach();
    return true;
}

///-----------------------------------------------------------------------------
///
bool notification::carrier_shared
(
    const std::string &car              ///< carrier name
)
{
    std::lock_guard<std::recursive_mutex> block(*carrier_mtx);

    auto ritr = carriers->find(car);

    return ritr != carriers->end() && ritr->second->options().shared;
}

///-----------------------------------------------------------------------------
///
std::vector<std::string> notification::shared_carriers
()
{
    std::lock_guard<std::recursive_mutex> block(*carrier_mtx);

    std::vector<std::string> names;

    for ( const auto &entry : *carriers )
    {
        if ( entry.second->options().shared )
            names.push_back(entry.first);
    }

    return names;
}

///-----------------------------------------------------------------------------
///
uint64_t notification::now_us
()
{
    return clock_.load(std::memory_order_acquire)->now_us();
}

///-----------------------------------------------------------------------------
///
void notification::publish_status
(
    const std::string &top,             ///< event name
    value details                       ///< event details
)
{
    package pkg(stamp_header(delivery::DISPATCH, delivery::DISPATCH, top, "prime.status", sizeof(value)), std::move(details));
    deliver_queued(pkg);
}
