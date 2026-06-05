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

#include "prime_connection.h"

#include <vector>
#include <iostream>

namespace prime
{
    class notification; // Forward declaration of prime::notification to avoid circular include
}

namespace prime
{

///-----------------------------------------------------------------------------
/// Receiver base class that provides automatic cleanup of bindings on destruction.
///
class receiver : public std::enable_shared_from_this<receiver>
{
    friend class notification;

    public:
    //-------------------------------------------------------------------------

    /// @brief Constructor
    receiver ();

    /// @brief Destructor - automatically disconnects all bindings
    ~receiver ();
    
    protected:
    //-------------------------------------------------------------------------

    /// @brief Unbind all bindings
    void unbind_all ();

    private:
    //-------------------------------------------------------------------------

    std::vector<scoped_connection> connections_;    ///< list of scoped connections
};

///-----------------------------------------------------------------------------
///
inline receiver::receiver
()
{
}

///-----------------------------------------------------------------------------
///
inline receiver::~receiver
()
{
    unbind_all();
}

///-----------------------------------------------------------------------------
///
inline void receiver::unbind_all
()
{
    connections_.clear();
}

}
