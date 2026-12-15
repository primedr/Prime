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
#include "prime_topic.h"

#include <map>
#include <queue>
#include <thread>
#include <optional>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <utility>
#include <atomic>
#include <fstream>
#include <functional>
#include <string>

namespace prime
{

///-----------------------------------------------------------------------------
/// Options chosen when a carrier is registered.
///
struct carrier_options
{
    bool shared = false;    ///< send this carrier's packages to the network and accept them from it
};

///-----------------------------------------------------------------------------
/// Provides/manages an isolated notification thread.
///
/// Delivery order: on one carrier, packages are delivered in the order they reach the carrier.
/// forward() reaches it at once, in the calling thread; dispatch() reaches it later, when the
/// notification thread hands it over. So a forward() can be delivered before packages from earlier
/// dispatch() calls. History is kept in timestamp order regardless of delivery order.
///
class carrier
{
    friend class notification;
    
    public:
    //-------------------------------------------------------------------------
    
    using share_hook = std::function<void(const package&)>;  ///< called with every package delivered on a shared carrier

    /// Constructor
    carrier ( const std::string &car, std::ofstream &file, const carrier_options &opt = {}, share_hook hook = {} );
    /// Destructor
    ~carrier ();
    
    /// @brief Add a function callback within the carrier
    binding_id bind ( const std::string &top, topic_callback &&clbk );
    /// @brief Remove an observer from the carrier
    void unbind ( const std::string &top, binding_id &cid );
    
    /// @brief Determine if the given callback id is valid
    bool bind_valid ( const std::string &top, const binding_id &cid ) const;
    
    /// @brief Enable/Disable logging
    void logging ( bool active );
    
    /// @brief Directly notify all receivers with the given package
    void forward ( const package &pkt );
    /// @brief Queue a package for asynchronous dispatch to receivers
    void dispatch ( const package &pkt );
    
    /// @brief Enable/Disable history
    void history ( bool active );
    /// @brief Assign the history limit for the carrier
    inline void history_limit ( size_t limit );
    /// @brief Retrieve the last package in the history for the given topic
    std::optional<package> history_last ( const std::string &top ) const;
    /// @brief Retrieve the package history list for the given topic
    package_list history_list ( const std::string &top, size_t cnt=1 ) const;
    /// @brief Clear all topic histories
    void history_clear ();
    /// @brief Clear the history for the given topic
    void history_clear ( const std::string &top );
    /// @brief Current count of packages in the history for the given topic
    size_t history_count ( const std::string &top ) const;
    /// @brief Options the carrier was registered with
    const carrier_options& options () const;

    private:
    //-------------------------------------------------------------------------
    
    using topic_map         = std::map<std::string, std::unique_ptr<topic>>;    ///< map of topics notified in the carrier
    using package_history   = std::map<std::string, package_list>;              ///< map of topic packages processed by the carrier
    
    /// @brief create a topic if it doesn't exist
    topic_map::iterator create_topic ( const std::string& name );
    
    /// @brief Ordering key of the newest package seen on a topic
    struct order_key
    {
        uint64_t    timestamp_us = 0;   ///< package timestamp
        std::string origin;             ///< publishing node
        uint64_t    run = 0;            ///< publishing process run
        uint64_t    id = 0;             ///< package number
    };

    /// @brief Record the package in history (in timestamp order); true if it is older than the topic's newest
    bool record ( const package &pkg );
    /// @brief Deliver a package to the topic's receivers, marking it late if needed
    void deliver ( topic &tp, const package &pkg, bool late );

    /// @brief Log the package in the current log file
    void log ( const package_pair& mp, const std::vector<std::pair<topic_callback, binding_id>>& obs );
    
    /// @brief Entry point for the thread
    void thread_entry ();
    
    std::string                 name;               ///< carrier name
    carrier_options             options_;           ///< options the carrier was registered with
    share_hook                  share_hook_;        ///< hands delivered packages to sharing (shared carriers only)
    std::unique_ptr<std::thread> thread;            ///< thread to handle the messages
    mutable std::mutex          mutex;              ///< mutex to protect topic map and binding
    std::condition_variable     queue_cond;         ///< condition variable when queue is waiting
    
    bool                        shutdown = false;   ///< shutdown the notification queue thread
    bool                        is_logging = false; ///< logging state
    bool                        is_history = false; ///< history recording state
    size_t max_history_per_topic_ = 1;              ///< Maximum number of history entries per topic (0 = unlimited)
    std::ofstream&              log_file;           ///< reference to the log file stream
    
    std::queue<package_pair>    dgram_queue;        ///< storage queue for packages waiting to be processed
    mutable std::mutex          queue_mutex;        ///< mutex to protect the dispatch queue
    
    topic_map                   top_map;            ///< map of topics currently registered with the carrier
    package_history             dgram_history;      ///< history of topic packages, oldest first by timestamp
    std::map<std::string, order_key> newest_;       ///< newest package seen per topic (kept when history is on or the carrier is shared)
    
    static std::mutex           log_mutex;          ///< mutex to protect logging across carriers
    mutable std::mutex          history_mutex;      ///< mutex to protect history recording (per-carrier)
    
    using Connection = std::pair<std::string, binding_id>; ///< tracks all binding created by the carrier for auto-binding during destruction
    
    binding_id                 next_callback_id_ = 0;      ///< per-carrier callback ID generator
    std::vector<Connection>     connections_;               ///< array of all the connections made to the carrier
    
    std::atomic<bool> active_{true};                ///< protects against SIOF (carrier destroyed before receivers)
};

#include "prime_carrier.hpp"

}
