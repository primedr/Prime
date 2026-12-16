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

#include "prime_carrier.h"
#include "prime_queue.h"
#include "prime_handle.h"
#include "prime_receiver.h"
#include "prime_connection.h"
#include "prime_any.h"
#include "prime_services.h"
#include "prime_transport.h"
#include "prime_value.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <tuple>
#include <chrono>
#include <type_traits>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief   Front-end interface for sending/receiving notifications.
///
/// @details See docs/Prime_Notification_User_Guide.md for a detailed description of the design and example
/// usages.
///
class notification : private delivery_target
{
    friend class connection;    // reads lifeline_

    // @brief Not allowed to copy this object.
    notification ( const notification& ) = delete;
    // @brief Not allowed to copy this object.
    notification& operator= ( const notification& ) = delete;
    
    public:
    //-------------------------------------------------------------------------
    
    /// @brief Retrieve instance of the notification interface
    inline static notification& default_instance ();
    /// @brief Assign the default instance to the notification interface
    static void default_instance ( std::shared_ptr<notification> def_inst );
    
    /// @brief Retrieve the current timestamp
    inline static const std::string timestamp();
    
    /// @brief Default Constructor
    notification ();
    /// @brief Destructor
    ~notification ();
    
    /// @brief Returns true if this notification instance is still alive/valid (safe to call unbind/etc on)
    inline bool is_active () const;
    
    /// @brief Determine if the given carrier has been connected
    bool carrier_available ( const std::string &car );
    /// @brief Retrieve list of currently available carriers
    std::vector<std::string> carrier_list ();
    
    /// @brief Bind a method callback to a notification topic with the given carrier
    binding_id bind ( const std::string &car, const std::string &top, handle<topic_signature> &&h );
    /// @brief Remove a previously bound callback from the given carrier
    void unbind ( const std::string &car, const std::string &top, binding_id &cid );
    /// @brief Determine if the given callback id is valid
    bool bind_valid ( const std::string &car, const std::string &top, const binding_id &cid );
    
    /// @brief Unbind all callbacks associated with the given receiver
    void unbind_all ( const void *receiver );

    /// @brief Directly forward an empty notification via the given carrier with no sender specified
    bool forward ( const std::string &car, const std::string &top, delivery del=delivery::FORWARD );
    /// @brief Directly forward a notification via given carrier over the given topic with no sender specified
    template < typename Tpld >
    bool forward ( const std::string &car, const std::string &top, const Tpld &pyld, delivery del=delivery::FORWARD );
    
    /// @brief Asyncronously send an empty notification via the given carrier with no sender specified
    bool dispatch ( const std::string &car, const std::string &top, delivery del=delivery::DISPATCH );
    /// @brief Asyncronously send a notification via given carrier over the given topic with no sender specified
    template < typename Tpld >
    bool dispatch ( const std::string &car, const std::string &top, const Tpld &pyld, delivery del=delivery::DISPATCH );
    
    /// @brief Set history true or false for the given carrier
    void history_active ( const std::string& car, bool state=true );
    /// @brief Set the maximum number of history entries to store per topic for the given carrier (0 = unlimited)
    void history_limit ( const std::string &car, size_t limit );
    /// @brief Retrieve the last entry in the history for the given topic
    std::optional<package> history_last ( const std::string &car, const std::string &top );
    /// @brief Retrieve the last entry in the history of every topic on the given carrier
    package_list history_last ( const std::string &car ) override;
    /// @brief Retrieve the entire entry list in the history for the given topic
    package_list history_list ( const std::string &car, const std::string &top );
    /// @brief Clear all the topic histories for the all carriers
    void history_clear ();
    /// @brief Clear all the topic histories for the given carrier
    void history_clear ( const std::string &car );
    /// @brief Clear the given topic history for the given carrier
    void history_clear ( const std::string &car, const std::string &top );
    /// @brief Current count of the given topic history for the given carrier
    size_t history_count ( const std::string &car, const std::string &top );
    
    ///@brief Set logging true or false for some carrier
    void log_open ( const std::string& car, const std::filesystem::path& pth="log.txt", bool state=true );
    /// @brief Closes the log file
    void log_close ();

    /// @brief Register a carrier, optionally with options such as shared
    bool carrier_register ( const std::string &car, const carrier_options &opt = {} );
    /// @brief Unregister a carrier
    bool carrier_unregister ( const std::string &car );

    /// @brief Use the given timestamper for every package from now on
    void timestamper_register ( std::shared_ptr<timestamper> ts );
    /// @brief Return to the system clock
    void timestamper_unregister ();

    /// @brief Use the given transport for every package from now on (a remote_transport starts sharing); false if one is already registered or it refuses
    bool transport_register ( std::shared_ptr<transport> trans );
    /// @brief Return to the local transport; false if the given transport isn't the registered one
    bool transport_unregister ( const std::shared_ptr<transport> &trans );
    
    private:
    //-------------------------------------------------------------------------

    /// @brief Entry point for the notification thread
    void thread_entry ();

    /// @brief Build a header stamped with the next timestamp, run and id
    pkg_header stamp_header ( delivery org, delivery dst, const std::string &top, const std::string &car, size_t p_size=0 );
    /// @brief Next timestamp: the timestamper's time, but never earlier than the previous one plus 1 µs
    uint64_t next_timestamp ();
    /// @brief The transport packages currently go through
    std::shared_ptr<transport> current_transport () const;

    // delivery_target: what the current transport may do with this instance

    /// @brief Deliver a package, keeping its header, to its carrier now
    bool deliver_now ( const package &pkg ) override;
    /// @brief Queue a package, keeping its header, for delivery on its carrier's thread
    bool deliver_queued ( const package &pkg ) override;
    /// @brief True if the carrier exists and is registered as shared
    bool carrier_shared ( const std::string &car ) override;
    /// @brief Names of the carriers registered as shared
    std::vector<std::string> shared_carriers () override;
    /// @brief Current time from the timestamper, without issuing a timestamp
    uint64_t now_us () override;
    /// @brief Publish a sharing event on the local prime.status carrier
    void publish_status ( const std::string &top, value details ) override;
    
    using carrier_map = std::map<std::string,std::unique_ptr<carrier>>;   ///< define a carrier map type
    using carrier_pair = std::pair<std::string,std::unique_ptr<carrier>>; ///< define a carrier pair type
    
    std::unique_ptr<carrier_map>            carriers;           ///< map of all connected carriers to their ID's
    std::unique_ptr<std::recursive_mutex>   carrier_mtx;        ///< critical section to protect carrier changes
    std::mutex                              logmtx;             ///< critical section to protect log file writes
    std::ofstream                           log_file;           ///< log file to write to
    
    prime::queue<package>                   dispatch_queue;     ///< notification queue
    
    std::atomic<bool>                        thread_shutdown;    ///< shutdown the notification queue thread (read by the notification thread)
    std::unique_ptr<std::thread>            thread;             ///< thread to process notifications
    
    // Registry for per-receiver bindings (used by unbind_all)
    
    mutable std::mutex receiver_mutex_;                                 ///< mutex to protect receiver bindings registry
    std::map<const void *, std::vector<std::tuple<std::string, std::string, binding_id>>> receiver_bindings_; ///< receiver pointer to list of (car, top, id)};

    std::atomic<bool> active_{true};                             ///< protects against SIOF (notification destroyed before receivers)
    std::shared_ptr<detail::lifeline> lifeline_ = std::make_shared<detail::lifeline>();   ///< shared with connections: whether this instance still exists

    std::atomic<timestamper*>                   clock_{nullptr};    ///< timestamper in use (owned by clocks_)
    std::vector<std::shared_ptr<timestamper>>   clocks_;            ///< every timestamper ever registered, kept alive so clock_ is always valid
    std::mutex                                  clock_mutex_;       ///< protects clocks_
    std::atomic<uint64_t>                       last_stamp_{0};     ///< most recent timestamp issued

    std::shared_ptr<transport>                  local_;             ///< the default local transport
    std::shared_ptr<transport>                  transport_;         ///< current transport (read and replaced with the atomic shared_ptr functions)
    std::mutex                                  transport_mutex_;   ///< serialises transport_register and transport_unregister
    
    static std::shared_ptr<notification>    def_instance;       ///< Default instance of the notification system
};

///-----------------------------------------------------------------------------
/// Helper function to bind a class method to a callback function. Uses variable templates to set the
/// approprate return type as a handle if the object inherits receiver.
///
template <typename Method, typename Obj, std::enable_if_t<std::is_invocable_v<Method, Obj&, const package&>, int> = 0>
inline handle<topic_signature> make_handle
(
    Method &&fn,    ///< Receiver class method
    Obj     &obj    ///< Receiver object
)
{
    auto h = detail::make_handle_impl<topic_signature, std::true_type>::create(std::forward<Method>(fn), obj);

    if constexpr (std::is_base_of_v<receiver, std::remove_reference_t<Obj>>)
    {
        h.owner_ = static_cast<receiver*>(&obj);
    }

    return h;
}

///-----------------------------------------------------------------------------
/// Helper function to bind a function to a callback function. This would be used for both class static methods
/// or global functions.
///
inline handle<topic_signature> make_handle
(
    topic_signature *fn  ///< receiver function
)
{
    return detail::make_handle_impl<topic_signature, std::false_type>::create(fn);
}

///-----------------------------------------------------------------------------
/// General-purpose make_handle — accepts any callable that can be invoked
/// with topic_signature (lambdas, functors, bound functions, etc.)
///
template <typename Callable, std::enable_if_t<std::is_invocable_v<Callable, const package&>, int> = 0>
inline handle<topic_signature> make_handle
(
    Callable&& callable ///< callable object
)
{
    // Wrap in a lambda that exactly matches topic_signature
    auto wrapper = [callable = std::forward<Callable>(callable)] (const package& pkg) mutable
    {
        std::invoke(callable, pkg);
    };

    return handle<topic_signature>{std::move(wrapper), nullptr};
}

#include "prime_notification.hpp"

}
