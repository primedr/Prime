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

#include "prime_carrier.h"
#include "prime_topic.h"

#include <fstream>
#include <iostream>
#include <chrono>
#include <iterator>
#include <tuple>
#include <utility>  // for std::move if needed later

using namespace prime;

std::mutex carrier::log_mutex;

///-----------------------------------------------------------------------------
///
carrier::carrier
(
    const std::string &car,         ///< carrier name
    std::ofstream &file,            ///< log file output stream
    const carrier_options &opt      ///< options chosen at registration
)
: name(car), options_(opt), shutdown(false), is_logging(false), is_history(false), log_file(file)
{
    thread = std::make_unique<std::thread>(&carrier::thread_entry, this);
}

///-----------------------------------------------------------------------------
///
carrier::~carrier
()
{
    active_.store(false, std::memory_order_relaxed);   // instant
    
    {   // join the thread
        std::unique_lock<std::mutex> lock(queue_mutex);
        shutdown = true;
        queue_cond.notify_all();
    }
    
    if (thread && thread->joinable())
    {
        thread->join();
    }
    
    // thread is destroyed automatically by unique_ptr
    
    // Automatically remove all callbacks registered by this carrier
    
    std::lock_guard<std::mutex> lock(mutex);
    
    for ( auto& conn : connections_ )
    {
        auto sitr = top_map.find(conn.first);
        if (sitr != top_map.end())
        {
            sitr->second->remove(conn.second);
        }
    }
    
    // Optional: clear flags (already destroyed, but explicit)
    
    is_logging = false;
    is_history = false;
}

///-----------------------------------------------------------------------------
/// @return the callback ID associated with this binding
///
binding_id carrier::bind
(
    const std::string &top,   ///< topic to be bound to the carrier
    topic_callback    &&clbk        ///< callback to be associated to the topic
)
{
    std::lock_guard<std::mutex> lock(mutex);
    
    auto sitr = top_map.find(top);
    
    if (sitr == top_map.end())
        sitr = create_topic(top);
    
    binding_id id = ++next_callback_id_;   // carrier-wide unique ID
    
    sitr->second->bind(std::move(clbk), id);
    
    // Store for auto-cleanup on destruction
    connections_.emplace_back(top, id);
    
    return id;
}

///-----------------------------------------------------------------------------
///
void carrier::unbind
(
    const std::string &top,     ///< topic currently to the carrier
    binding_id &cid            ///< ID associated with the callback
)
{
    if (!active_.load(std::memory_order_relaxed))
            return;

    try
    {
        std::lock_guard<std::mutex> lock(mutex);
        
        auto sitr = top_map.find(top);
        
        if (sitr != top_map.end())
        {
            sitr->second->remove(cid);
            cid = invalid_callback_id;
        }
    }
    catch (...)
    {
        // Silent - shutdown race, ignore
    }
}

///-----------------------------------------------------------------------------
///
void carrier::forward
(
    const package &pkg  ///< package to be forwarded
)
{
    if (!active_.load(std::memory_order_relaxed))
            return;

    try
    {
        std::lock_guard<std::mutex> lock(mutex);
        
        const auto &hdr = pkg.header();
        auto sitr = top_map.find(hdr.topic);
        
        // Logging (if enabled and topic exists)
        if (is_logging && sitr != top_map.end())
        {
            log({hdr.topic, pkg}, sitr->second->receivers());
        }
        
        // History storage (protected, happens even if no receivers/topic yet)
        const bool late = record(pkg);
        
        // Notify receivers if topic exists
        if (sitr != top_map.end())
        {
            deliver(*sitr->second, pkg, late);
        }
    }
    catch (...)
    {
        // Silent - shutdown race, ignore
    }
}

///-----------------------------------------------------------------------------
///
void carrier::dispatch
(
    const package &pkg  ///< package to be dispatched
)
{
    if (!active_.load(std::memory_order_relaxed))
            return;

    try
    {
        std::lock_guard<std::mutex> lock(queue_mutex);
        dgram_queue.emplace(pkg.header().topic, pkg);
        queue_cond.notify_all();
    }
    catch (...)
    {
        // Silent - shutdown race
    }
}

///-----------------------------------------------------------------------------
///
carrier::topic_map::iterator carrier::create_topic
(
    const std::string &name     ///< topic name
)
{
    auto [it, inserted] = top_map.emplace(
        name,
        std::make_unique<topic>()
    );
    return it;
}

///-----------------------------------------------------------------------------
/// Keeps each topic's history sorted by (timestamp, origin, run, id). The usual case, a package
/// newer than everything held, is appended without searching. Ordering is only tracked when the
/// carrier keeps history or is shared, so plain carriers pay nothing for it.
///
bool carrier::record
(
    const package &pkg      ///< package being delivered
)
{
    std::lock_guard<std::mutex> hlock(history_mutex);

    if ( !is_history && !options_.shared )
    {
        return false;
    }

    const auto &hdr = pkg.header();

    // Late if older than the newest package already seen on this topic

    bool late = false;
    auto nitr = newest_.find(hdr.topic);

    if ( nitr == newest_.end() )
    {
        newest_.emplace(hdr.topic, order_key{hdr.timestamp_us, hdr.origin, hdr.run, hdr.id});
    }
    else
    {
        const order_key &newest = nitr->second;

        late = std::tie(hdr.timestamp_us, hdr.origin, hdr.run, hdr.id)
             < std::tie(newest.timestamp_us, newest.origin, newest.run, newest.id);

        if ( !late )
        {
            nitr->second = order_key{hdr.timestamp_us, hdr.origin, hdr.run, hdr.id};
        }
    }

    if ( !is_history )
    {
        return late;
    }

    auto &topic_history = dgram_history[hdr.topic];  // creates entry if missing

    // Walk back from the newest end to the insertion point

    auto pos = topic_history.end();

    while ( pos != topic_history.begin() && hdr.precedes(std::prev(pos)->header()) )
    {
        --pos;
    }

    auto inserted = topic_history.insert(pos, pkg);

    if ( late )
    {
        inserted->header_mutable().flags |= pkg_flag::LATE;
    }

    // Trim the oldest entries beyond the limit

    if (max_history_per_topic_ > 0)
    {
        while (topic_history.size() > max_history_per_topic_)
        {
            topic_history.pop_front();
        }
    }

    return late;
}

///-----------------------------------------------------------------------------
///
void carrier::deliver
(
    topic &tp,              ///< topic whose receivers are called
    const package &pkg,     ///< package to deliver
    bool late               ///< true if the package is older than the topic's current value
)
{
    if ( !late )
    {
        tp.notify(pkg);
        return;
    }

    package marked(pkg);
    marked.header_mutable().flags |= pkg_flag::LATE;
    tp.notify(marked);
}

///-----------------------------------------------------------------------------
///
void carrier::log
(
    const package_pair &dp,                                   ///< package pair to be logged
    const std::vector<std::pair<topic_callback, binding_id>>& obs  ///< list of callbacks
)
{
    std::lock_guard<std::mutex> lock(log_mutex);

    if (!is_logging || !log_file.is_open())
    {
        return;
    }

    const auto &hdr = dp.second.header();

    log_file << hdr.carrier << ","
             << hdr.topic << ","
             << hdr.packet_size << ","
             << obs.size() << "\n";
}

///-----------------------------------------------------------------------------
///
package_list carrier::history_list
(
    const std::string &top,     ///< topic name
    size_t /*cnt*/              ///< currently unused – could be used for limiting in future
)
const
{
    std::lock_guard<std::mutex> lock(history_mutex);

    auto it = dgram_history.find(top);
    if (it != dgram_history.end())
    {
        return it->second;      // returns a copy — safe after lock releases
    }

    return {};
}

///-----------------------------------------------------------------------------
///
std::optional<package> carrier::history_last
(
    const std::string &top      ///< topic name
)
const
{
    std::lock_guard<std::mutex> lock(history_mutex);

    auto it = dgram_history.find(top);
    if (it == dgram_history.end() || it->second.empty())
    {
        return std::nullopt;
    }

    return it->second.back();
}

///-----------------------------------------------------------------------------
/// History is kept in timestamp order, so each topic's last entry is its
/// current value. This is what a shared carrier offers peers that synchronise
/// from it; a carrier without history has nothing to offer.
///
package_list carrier::history_last
()
const
{
    std::lock_guard<std::mutex> lock(history_mutex);

    package_list values;

    for ( const auto &entry : dgram_history )
    {
        if ( !entry.second.empty() )
        {
            values.push_back(entry.second.back());
        }
    }

    return values;
}

///-----------------------------------------------------------------------------
///
void carrier::history_clear
()
{
    std::lock_guard<std::mutex> lock(history_mutex);
    dgram_history.clear();
    newest_.clear();
}

///-----------------------------------------------------------------------------
///
void carrier::history_clear
(
    const std::string &top      ///< topic name
)
{
    std::lock_guard<std::mutex> lock(history_mutex);
    dgram_history.erase(top);
    newest_.erase(top);
}

///-----------------------------------------------------------------------------
///
size_t carrier::history_count
(
    const std::string &top      ///< topic name
)
const
{
    std::lock_guard<std::mutex> lock(history_mutex);

    auto it = dgram_history.find(top);
    return (it != dgram_history.end()) ? it->second.size() : 0;
}

///-----------------------------------------------------------------------------
///
void carrier::thread_entry
()
{
    while (true)
    {
        std::unique_lock<std::mutex> lock(queue_mutex);

        queue_cond.wait(lock, [this]
        {
            return shutdown || !dgram_queue.empty();
        });

        if (shutdown)
        {
            return;
        }

        while (!dgram_queue.empty() && !shutdown)
        {
            auto dgram = std::move(dgram_queue.front());
            dgram_queue.pop();
            
            std::lock_guard<std::mutex> lock(mutex);

            const auto &hdr = dgram.second.header();

            // History storage (same policy as forward)
            
            const bool late = record(dgram.second);

            // Notification
            auto sitr = top_map.find(hdr.topic);
            
            if (sitr != top_map.end())
            {
                if (is_logging)
                {
                    log(dgram, sitr->second->receivers());
                }
                try
                {
                    deliver(*sitr->second, dgram.second, late);
                }
                catch (...)
                {
                }
            }
        }
    }
}
