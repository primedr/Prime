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


namespace prime
{
    class notification; // Forward declaration of prime::notification to avoid circular include
}

namespace prime
{

///-----------------------------------------------------------------------------
/// Connection object representing a bound callback.
///
class connection
{
    public:
    //-------------------------------------------------------------------------
    
    /// @brief Default Constructor
    connection () : n_(nullptr), car_(), top_(), id_(invalid_callback_id), disconnected_(false) {}
    /// @brief Constructor
    connection ( notification *n, const std::string &car, const std::string &top, binding_id id );
    /// @brief Move constructor
    connection ( connection &&other ) noexcept;
    /// @brief Destructor
    ~connection ();
    
    /// @brief Move assignment
    connection &operator= ( connection &&other ) noexcept;
    
    /// @brief Disconnect the callback
    void disconnect ();
    /// @brief Check if the callback is still connected
    bool connected () const;
    
    public:
    //-------------------------------------------------------------------------
    
    notification *n_;       ///< notification instance (forward-declared)
    std::string car_;       ///< carrier name
    std::string top_;       ///< topic name
    binding_id id_;        ///< callback ID
    bool disconnected_ = false;   ///<
};

///-----------------------------------------------------------------------------
/// Scoped connection object that automatically disconnects on destruction.
///
class scoped_connection
{
    public:
    //-------------------------------------------------------------------------

    scoped_connection() : conn_(), valid_(false) {}
    /// @brief Constructor
    scoped_connection ( connection&& conn );
    /// @brief Move constructor
    scoped_connection ( scoped_connection&& other ) noexcept;
    /// @brief Destructor - automatically disconnects
    ~scoped_connection ();

    /// @brief Move assignment
    scoped_connection& operator= ( scoped_connection&& other ) noexcept;


    // No copy allowed
    scoped_connection ( const scoped_connection& ) = delete;
    scoped_connection& operator= ( const scoped_connection& ) = delete;

    private:
    //-------------------------------------------------------------------------

    connection conn_;       ///< connection to manage
    bool       valid_;      ///< validity flag
};

///-----------------------------------------------------------------------------
///
inline scoped_connection& scoped_connection::operator=
(
    scoped_connection&& other   ///< scoped connection to move
)
noexcept
{
    if (this != &other)
    {
        // Disconnect existing connection before overwriting it
        if (valid_)
        {
            try { conn_.disconnect(); } catch (...) {}
        }
        
        conn_ = std::move(other.conn_);
        valid_ = other.valid_;
        other.valid_ = false;
    }
    return *this;
}

}
