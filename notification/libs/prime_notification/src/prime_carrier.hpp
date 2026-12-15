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
inline bool carrier::bind_valid
(
    const std::string &top,     ///< topic string
    const binding_id &cid      ///< ID associated with the carrier and topic reporting
)
const
{
    std::lock_guard<std::mutex> lock(mutex);
    auto sitr = top_map.find(top);
    if (sitr == top_map.end()) return false;
    return sitr->second->is_valid(cid);
}

///-----------------------------------------------------------------------------
///
inline void carrier::logging
(
    bool active     ///< active state being requested
)
{
    std::lock_guard<std::mutex> lock(mutex);
    is_logging = active;
}

///-----------------------------------------------------------------------------
///
inline void carrier::history
(
    bool active     ///< active state being requested
)
{
    std::lock_guard<std::mutex> lock(history_mutex);
    is_history = active;
}

///-----------------------------------------------------------------------------
///
inline void carrier::history_limit
(
    size_t limit    ///< Maximum history entries per topic (0 = unlimited)
)
{
    max_history_per_topic_ = limit;
    
    if (limit == 0) return;     // unlimited — nothing to trim
    
    // Trim any topics that already exceed the new limit
    std::lock_guard<std::mutex> lock(history_mutex);
    for (auto& [topic_name, history] : dgram_history)
    {
        while (history.size() > limit)
            history.pop_front();
    }
}

///-----------------------------------------------------------------------------
///
inline const carrier_options& carrier::options
()
const
{
    return options_;
}
