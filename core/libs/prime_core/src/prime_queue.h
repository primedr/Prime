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

#include <queue>
#include <mutex>
#include <condition_variable>
#include <stdexcept>  // for runtime_error in front()

namespace prime
{

///-----------------------------------------------------------------------------
/// A thread-safe, blocking queue with shutdown support
///
template <typename Type>
class queue
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Constructor
    queue() : shutdown_(false) {}
    /// @brief Destructor - automatically shuts down to unblock waiters
    ~queue() { shutdown(); }

    /// @brief Determine if the queue is empty
    bool empty () const;
    /// @brief Wait for an object to be pushed (blocks until non-empty or shutdown)
    void wait ();
    /// @brief Add an object to the back of the queue (copies)
    void push (const Type &obj);
    /// @brief Add an object to the back of the queue (moves)
    void push (Type &&obj);
    /// @brief Emplace an object directly (avoids copy/move)
    template <typename... Args> void emplace ( Args&&... args );
    /// @brief Retrieve and remove the front object (throws if empty)
    Type front ();
    /// @brief Clear the contents of the queue
    void clear ();
    /// @brief Shutdown the queue processing (unblocks all waiters)
    void shutdown ();
    /// @brief Retrieve the current size of the queue
    size_t size () const;

    private:
    //-------------------------------------------------------------------------

    bool                        shutdown_;      ///< Shutdown flag
    std::queue<Type>            queue_;         ///< Internal storage
    mutable std::mutex          mutex_;         ///< Protection mutex (mutable for const methods)
    std::condition_variable     cv_;            ///< Condition variable for notifications
};

///-----------------------------------------------------------------------------
///
template <typename Type>
inline bool queue<Type>::empty
()
const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.empty();
}

///-----------------------------------------------------------------------------
///
template <typename Type>
inline void queue<Type>::wait
()
{
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this]{ return !queue_.empty() || shutdown_; });
}

///-----------------------------------------------------------------------------
///
template <typename Type>
void queue<Type>::push
 (
    const Type &obj     ///< object being pushed (copied)
)
{
    bool notify = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);

        bool was_empty = queue_.empty();
        queue_.push(obj);
        notify = was_empty;
    }

    if (notify)
    {
        cv_.notify_one();
    }
}

///-----------------------------------------------------------------------------
///
template <typename Type>
void queue<Type>::push
 (
    Type &&obj     ///< object being pushed (moved)
)
{
    bool notify = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);

        bool was_empty = queue_.empty();
        queue_.push(std::move(obj));
        notify = was_empty;
    }

    if (notify)
    {
        cv_.notify_one();
    }
}

///-----------------------------------------------------------------------------
///
template <typename Type> template <typename... Args>
void queue<Type>::emplace
(
    Args&&... args      ///< variable arguments
)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.emplace(std::forward<Args>(args)...);
    }
    cv_.notify_all();
}

///-----------------------------------------------------------------------------
///
template <typename Type>
Type queue<Type>::front
()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (queue_.empty())
    {
        throw std::runtime_error("queue::front() called on empty queue");
    }
    Type val = std::move(queue_.front());
    queue_.pop();
    return val;
}

///-----------------------------------------------------------------------------
///
template <typename Type>
inline void queue<Type>::clear
()
{
    std::lock_guard<std::mutex> lock(mutex_);
    queue_ = std::queue<Type>();
    cv_.notify_all();
}

///-----------------------------------------------------------------------------
///
template <typename Type>
void queue<Type>::shutdown
()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdown_ = true;
    }
    cv_.notify_all();
}

///-----------------------------------------------------------------------------
///
template <typename Type>
inline size_t queue<Type>::size
()
const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}

}
