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

#include "prime_loopback.h"

#include <algorithm>
#include <chrono>

using namespace prime;

///-----------------------------------------------------------------------------
///
loopback_transport::loopback_transport
(
    std::weak_ptr<loopback_hub> hub,    ///< hub this transport joins
    size_t max_frame                    ///< largest frame accepted
)
: hub_(std::move(hub)), max_frame_(max_frame)
{
}

///-----------------------------------------------------------------------------
///
loopback_transport::~loopback_transport
()
{
    open_ = false;
}

///-----------------------------------------------------------------------------
///
bool loopback_transport::send
(
    const uint8_t *data,                ///< frame bytes
    size_t len                          ///< frame length
)
noexcept
{
    if ( !open_ || len > max_frame_ )
        return false;

    auto hub = hub_.lock();

    if ( !hub )
        return false;

    try
    {
        hub->submit(this, data, len);
        return true;
    }
    catch (...)
    {
        return false;
    }
}

///-----------------------------------------------------------------------------
///
size_t loopback_transport::max_frame_size
()
const noexcept
{
    return max_frame_;
}

///-----------------------------------------------------------------------------
///
bool loopback_transport::encrypted
()
const noexcept
{
    return false;
}

///-----------------------------------------------------------------------------
///
void loopback_transport::open
()
{
    open_ = true;
    opened();
}

///-----------------------------------------------------------------------------
///
void loopback_transport::close
()
{
    open_ = false;
    closed();
}

///-----------------------------------------------------------------------------
///
bool loopback_transport::is_open
()
const noexcept
{
    return open_;
}

///-----------------------------------------------------------------------------
///
void loopback_transport::deliver
(
    const std::vector<uint8_t> &frame   ///< frame from another transport
)
{
    if ( open_ )
        received(frame.data(), frame.size());
}

///-----------------------------------------------------------------------------
///
std::shared_ptr<loopback_hub> loopback_hub::create
(
    bool deterministic,                 ///< frames wait for deliver_all()
    size_t max_frame,                   ///< largest frame transports accept
    uint32_t seed                       ///< seed for fault decisions
)
{
    return std::shared_ptr<loopback_hub>(new loopback_hub(deterministic, max_frame, seed));
}

///-----------------------------------------------------------------------------
///
loopback_hub::loopback_hub
(
    bool deterministic,                 ///< frames wait for deliver_all()
    size_t max_frame,                   ///< largest frame transports accept
    uint32_t seed                       ///< seed for fault decisions
)
: deterministic_(deterministic), max_frame_(max_frame), rng_(seed)
{
    if ( !deterministic_ )
        thread_ = std::thread(&loopback_hub::thread_entry, this);
}

///-----------------------------------------------------------------------------
///
loopback_hub::~loopback_hub
()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }

    wake_.notify_all();

    if ( thread_.joinable() )
        thread_.join();
}

///-----------------------------------------------------------------------------
///
std::shared_ptr<loopback_transport> loopback_hub::connect
()
{
    std::shared_ptr<loopback_transport> trans(new loopback_transport(weak_from_this(), max_frame_));

    std::lock_guard<std::mutex> lock(mutex_);
    members_.push_back(trans);
    return trans;
}

///-----------------------------------------------------------------------------
///
void loopback_hub::set_faults
(
    const faults &f                     ///< new fault settings
)
{
    std::lock_guard<std::mutex> lock(mutex_);
    faults_ = f;
}

///-----------------------------------------------------------------------------
///
size_t loopback_hub::pending
()
const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_.size();
}

///-----------------------------------------------------------------------------
///
uint64_t loopback_hub::steady_us
()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

///-----------------------------------------------------------------------------
///
void loopback_hub::submit
(
    const loopback_transport *from,     ///< sending transport
    const uint8_t *data,                ///< frame bytes
    size_t len                          ///< frame length
)
{
    std::vector<transit> now;

    {
        std::lock_guard<std::mutex> lock(mutex_);

        std::uniform_real_distribution<double> chance(0.0, 1.0);

        if ( chance(rng_) < faults_.drop )
            return;

        const int copies = ( chance(rng_) < faults_.duplicate ) ? 2 : 1;

        for ( int k = 0; k < copies; ++k )
        {
            transit frame{ steady_us() + faults_.latency_us, from, std::vector<uint8_t>(data, data + len) };

            if ( deterministic_ || faults_.latency_us > 0 )
                pending_.push_back(std::move(frame));
            else
                now.push_back(std::move(frame));
        }
    }

    if ( !now.empty() )
    {
        for ( const auto &frame : now )
            fan_out(frame);
    }
    else
    {
        wake_.notify_one();
    }
}

///-----------------------------------------------------------------------------
/// Delivered outside the hub lock: each transport only queues the frame for its engine.
///
void loopback_hub::fan_out
(
    const transit &frame                ///< frame to deliver
)
{
    std::vector<std::shared_ptr<loopback_transport>> targets;

    {
        std::lock_guard<std::mutex> lock(mutex_);

        for ( auto itr = members_.begin(); itr != members_.end(); )
        {
            if ( auto member = itr->lock() )
            {
                if ( member.get() != frame.from )
                    targets.push_back(std::move(member));
                ++itr;
            }
            else
            {
                itr = members_.erase(itr);
            }
        }
    }

    for ( const auto &target : targets )
        target->deliver(frame.bytes);
}

///-----------------------------------------------------------------------------
///
size_t loopback_hub::deliver_all
()
{
    std::deque<transit> batch;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        batch.swap(pending_);

        // Reorder: move some frames later in the batch
        std::uniform_real_distribution<double> chance(0.0, 1.0);

        for ( size_t k = 0; k + 1 < batch.size(); ++k )
        {
            if ( chance(rng_) < faults_.reorder )
            {
                std::uniform_int_distribution<size_t> later(k + 1, batch.size() - 1);
                std::swap(batch[k], batch[later(rng_)]);
            }
        }
    }

    for ( const auto &frame : batch )
        fan_out(frame);

    return batch.size();
}

///-----------------------------------------------------------------------------
///
void loopback_hub::thread_entry
()
{
    std::unique_lock<std::mutex> lock(mutex_);

    while ( !stopping_ )
    {
        if ( pending_.empty() )
        {
            wake_.wait(lock);
            continue;
        }

        const uint64_t now = steady_us();

        if ( pending_.front().due_us > now )
        {
            wake_.wait_for(lock, std::chrono::microseconds(pending_.front().due_us - now));
            continue;
        }

        transit frame = std::move(pending_.front());
        pending_.pop_front();

        lock.unlock();
        fan_out(frame);
        lock.lock();
    }
}
