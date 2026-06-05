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

#include "prime_connection.h"
#include "prime_carrier.h"
#include "prime_notification.h"

using namespace prime;

///-----------------------------------------------------------------------------
///
connection::connection
(
    notification *n,        ///< notification instance
    const std::string &car, ///< carrier name
    const std::string &top, ///< topic name
    binding_id id          ///< callback ID
)
: n_(n), car_(car), top_(top), id_(id)
{
}

///-----------------------------------------------------------------------------
///
connection::connection
(
    connection &&other      ///< connection to move
)
noexcept
: n_(other.n_), car_(std::move(other.car_)), top_(std::move(other.top_)), id_(other.id_), disconnected_(other.disconnected_)
{
    other.n_ = nullptr;
    other.id_ = invalid_callback_id;
    other.disconnected_ = true;
}

///-----------------------------------------------------------------------------
///
connection::~connection
()
{
}

///-----------------------------------------------------------------------------
///
void connection::disconnect
()
{
    if (n_ && !disconnected_)
    {
        // Safe even if the notification was already destroyed (SIOF)
 
        if (n_->is_active() )
        {
            try
            {
                n_->unbind(car_, top_, id_);
            }
            catch (...)
            {
                // Best-effort during shutdown - ignore any failure
                // (carrier may already be destroyed)
            }
        }

        // else: program is exiting, notification already gone → just mark as disconnected
        disconnected_ = true;
    }
}

///-----------------------------------------------------------------------------
///
bool connection::connected
()
const
{
    return n_->bind_valid(car_, top_, id_);
}

///-----------------------------------------------------------------------------
///
connection& connection::operator=
(
    connection &&other      ///< connection to move
)
noexcept
{
    if (this != &other)
    {
        n_ = other.n_;
        car_ = std::move(other.car_);
        top_ = std::move(other.top_);
        id_ = other.id_;
        disconnected_ = other.disconnected_;

        other.n_ = nullptr;
        other.id_ = invalid_callback_id;
        other.disconnected_ = true;
    }
    return *this;
}
///-----------------------------------------------------------------------------
///
scoped_connection::scoped_connection
(
    connection &&conn ///< connection to scope
)
: conn_(std::move(conn)), valid_(true)
{
}

///-----------------------------------------------------------------------------
///
scoped_connection::~scoped_connection
()
{
    if (valid_)
    {
        try
        {
            conn_.disconnect();
        }
        catch (const std::exception& e)
        {
            return;
        }
        catch (...)
        {
            return;
        }
    }
}
///-----------------------------------------------------------------------------
///
scoped_connection::scoped_connection
(
    scoped_connection&& other   ///<  other scoped connection to move
)
noexcept
: conn_(std::move(other.conn_)), valid_(other.valid_)
{
    other.valid_ = false;   // mark source as moved-from so it does NOT disconnect
}
