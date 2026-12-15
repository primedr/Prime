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

///-----------------------------------------------------------------------------
///
inline notification& notification::default_instance
()
{
    if ( !def_instance )
        def_instance = std::make_shared<notification>();

    return *def_instance;
}

///-----------------------------------------------------------------------------
///
inline bool notification::is_active
()
const
{
    return active_.load(std::memory_order_acquire);
}

///-----------------------------------------------------------------------------
///
inline const std::string notification::timestamp
()
{
    static std::mutex ts_mutex;
    std::lock_guard<std::mutex> lock(ts_mutex);

    const auto now = std::chrono::system_clock::now();
    const std::time_t t_c = std::chrono::system_clock::to_time_t(now);
    auto fractional_seconds = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch() % std::chrono::seconds(1)).count();

    std::stringstream ts;
    ts << std::put_time(std::localtime(&t_c), "%Y-%m-%d %H:%M:%S")
       << "." << std::setfill('0') << std::setw(3) << fractional_seconds;

    return ts.str();
}

///-----------------------------------------------------------------------------
///
template < typename Tpld >
bool notification::forward
(
    const std::string &car,     ///< string representing the notification carrier routing
    const std::string &top,     ///< string representing the notification topic
    const Tpld &pyld,           ///< the content data to be sent
    delivery del                ///< response mechanism being requested
)
{
    // compute the timestamp and save into the package

    package pkg(pkg_header(timestamp(), delivery::FORWARD, del, top, car, sizeof(Tpld)), pyld);

    // push to the appropriate carrier

    carrier_map::iterator ritr = carriers->find(car);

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
template < typename Tpld >
bool notification::dispatch
(
     const std::string &car,    ///< string representing the notification carrier routing
     const std::string &top,    ///< string representing the notification topic
     const Tpld &pyld,          ///< the content data to be sent
     delivery del               ///< response mechanism being requested
)
{
    package pkg(pkg_header(timestamp(), delivery::DISPATCH, del, top, car, sizeof(Tpld)), pyld);

    // push to the notification queue

    dispatch_queue.push(pkg);

    return true;
}

///-----------------------------------------------------------------------------
/// Clear all topic histories across all carriers
///
inline void notification::history_clear
()
{
    std::unique_lock<std::recursive_mutex> lock(*carrier_mtx);

    for (auto& pair : *carriers)
    {
        pair.second->history_clear();
    }
}

///-----------------------------------------------------------------------------
/// Clear all topic histories for a specific carrier
///
inline void notification::history_clear
(
    const std::string &car  ///< carrier name
)
{
    std::unique_lock<std::recursive_mutex> lock(*carrier_mtx);

    auto itr= carriers->find(car);
    
    if (itr != carriers->end())
    {
        itr->second->history_clear();
    }
}

///-----------------------------------------------------------------------------
/// Clear history for a specific topic on a specific carrier
///
inline void notification::history_clear
(
    const std::string &car, ///< carrier name
    const std::string &top  ///< topic name
)
{
    std::unique_lock<std::recursive_mutex> lock(*carrier_mtx);

    auto itr = carriers->find(car);
    
    if (itr != carriers->end())
    {
        itr->second->history_clear(top);
    }
}

///-----------------------------------------------------------------------------
/// Get the number of stored history entries for a topic on a carrier
///
inline size_t notification::history_count
(
    const std::string &car, ///< carrier name
    const std::string &top  ///< topic name
)
{
    std::unique_lock<std::recursive_mutex> lock(*carrier_mtx);

    auto itr = carriers->find(car);
    
    if (itr != carriers->end())
    {
        return itr->second->history_count(top);
    }

    return 0;
}
