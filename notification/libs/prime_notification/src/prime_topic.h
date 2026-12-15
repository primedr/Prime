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
#include "prime_handle.h"

#include <vector>
#include <memory>
#include <functional>
#include <unordered_map>
#include <cstddef>
#include <utility>
#include <mutex>

namespace prime
{

using topic_signature     = void(const package&);                     ///< Topic callback function signature
using topic_callback      = std::function<topic_signature>;           ///< Topic callback function type for receiving packages

constexpr binding_id invalid_callback_id = static_cast<binding_id>(-1);  ///< sentinel valueNon

///-----------------------------------------------------------------------------
/// The topic class works in conjunction with the observer class to
/// implement a subject-observer design pattern.
///
/// The topic allows for the registering of receivers to an event. When
/// the topic is updated, all of the registered receivers are notified.
///
class topic
{
    public:
    //-------------------------------------------------------------------------
    
    /// @brief Constructor for an unnamed topic
    topic ();
    /// @brief Destructor
    ~topic ();
    
    /// @brief Determine if the given callback id is still registered
    bool is_valid ( binding_id id );
    
    /// @brief add observer to the set of receivers
    void bind ( topic_callback &&clbk, binding_id id );
    /// @brief remove observer from the set of receivers
    void remove ( binding_id clbk );
    
    /// @brief Retrieve the number of currently registered receivers
    inline size_t count () const;
    
    /// @brief Notify all registered receivers
    void notify ( const package &pkg );
    
    /// @brief Remove all the receivers of this topic
    inline void clear ();
    
    /// @brief Retrieve the list of registered receivers
    inline const std::vector<std::pair<topic_callback, binding_id>>& receivers ();
    
    private:
    //-------------------------------------------------------------------------

    using Observer = std::pair<topic_callback, binding_id>;
    using ListIter = std::vector<std::pair<topic_callback, std::weak_ptr<void>>>::iterator;

    std::mutex          mutex;                              ///< send protection mutex
        
    std::vector<Observer> obs_list;                         ///< set of registered receivers with lifetime trackers
    std::unordered_map<binding_id, size_t> id_to_index_;   ///< mapping of IDs to indexes
};

///-----------------------------------------------------------------------------
///
inline size_t topic::count
()
const
{
    return obs_list.size();
}

///-----------------------------------------------------------------------------
///
inline const std::vector<std::pair<topic_callback, binding_id>>& topic::receivers
()
{
    return obs_list;
}

///-----------------------------------------------------------------------------
///
inline void topic::clear
()
{
    std::unique_lock<std::mutex> block(mutex);
    
    obs_list.clear();
    id_to_index_.clear();
}

}
