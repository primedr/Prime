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

#include "prime_transport.h"

using namespace prime;

///-----------------------------------------------------------------------------
///
bool local_transport::attach
(
    delivery_target &target     ///< notification instance to deliver into
)
{
    target_.store(&target, std::memory_order_release);
    return true;
}

///-----------------------------------------------------------------------------
/// The target stays set, so a publish that started before unregistering still delivers.
///
void local_transport::detach
()
{
}

///-----------------------------------------------------------------------------
///
bool local_transport::forward
(
    const package &pkg          ///< package to deliver
)
{
    delivery_target *target = target_.load(std::memory_order_acquire);

    return target ? target->deliver_now(pkg) : false;
}

///-----------------------------------------------------------------------------
///
bool local_transport::dispatch
(
    const package &pkg          ///< package to deliver
)
{
    delivery_target *target = target_.load(std::memory_order_acquire);

    return target ? target->deliver_queued(pkg) : false;
}
