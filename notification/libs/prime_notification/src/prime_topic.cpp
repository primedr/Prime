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

#include "prime_topic.h"

#include <iostream>
#include <memory>

using namespace prime;

///-----------------------------------------------------------------------------
///
topic::topic
()
{
}

///-----------------------------------------------------------------------------
///
topic::~topic
()
{
}

///-----------------------------------------------------------------------------
///
bool topic::is_valid
(
    binding_id id  ///< ID associated with the registered callback
)
{
    std::unique_lock<std::mutex> block(mutex);
    
    return id_to_index_.find(id) != id_to_index_.end();
}

///-----------------------------------------------------------------------------
///
void topic::bind
(
    topic_callback  &&clbk,   ///< callback to be bound
    binding_id     id      ///< callback ID to assign
)
{
    std::unique_lock<std::mutex> block(mutex);
    
    size_t idx = obs_list.size();
    obs_list.emplace_back(std::move(clbk), id);
    id_to_index_[id] = idx;
}

///-----------------------------------------------------------------------------
///
void topic::remove
(
    binding_id id  ///< ID associated with the registered callback
)
{
    std::unique_lock<std::mutex> block(mutex);
    
    auto map_it = id_to_index_.find(id);
    
    if (map_it == id_to_index_.end())
    {
        return;  // not found → already removed or invalid
    }
    
    size_t idx = map_it->second;
    
    // Swap with last element and pop (O(1) amortized)
    
    if (idx < obs_list.size() - 1)
    {
        // Move last element to idx position
        obs_list[idx] = std::move(obs_list.back());
        
        // Update the moved element's index in the map
        binding_id moved_id = obs_list[idx].second;
        id_to_index_[moved_id] = idx;
    }
    
    // Remove the last element
    obs_list.pop_back();
    
    // Clean up the map entry
    id_to_index_.erase(map_it);
}

///-----------------------------------------------------------------------------
///
void topic::notify
(
    const package &pkg  ///< data package to be delivered
)
{
    std::unique_lock<std::mutex> block(mutex);
    
    size_t i = 0;
    while (i < obs_list.size())
    {
        auto& tup = obs_list[i];
        
        try
        {
            tup.first(pkg);
        }
        catch (const std::exception& e)
        {
            return;
        }
        catch (...)
        {
            return;
        }
        
        ++i;
    }
}
