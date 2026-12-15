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

#include <array>
#include <cstddef>
#include <cstdint>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief   Hashing used for frame authentication.
///
/// SHA-256 (FIPS 180-4), HMAC-SHA256 (RFC 2104) and PBKDF2-HMAC-SHA256
/// (RFC 8018), written in standard C++ with no dependencies. These provide
/// authentication only; Prime contains no encryption.
///
namespace crypto
{

using digest = std::array<uint8_t, 32>;    ///< a SHA-256 or HMAC-SHA256 result

///-----------------------------------------------------------------------------
/// @brief   Incremental SHA-256.
///
class sha256
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Start a new hash
    sha256 ();

    /// @brief Add bytes to the hash
    void update ( const uint8_t *data, size_t len );
    /// @brief Finish and return the digest (the object must be reset before reuse)
    digest finish ();
    /// @brief Start again
    void reset ();

    /// @brief Hash a buffer in one call
    static digest hash ( const uint8_t *data, size_t len );

    private:
    //-------------------------------------------------------------------------

    /// @brief Process one 64-byte block
    void compress ( const uint8_t *block );

    std::array<uint32_t, 8> state_;         ///< hash state
    std::array<uint8_t, 64> buffer_;        ///< partial block
    size_t                  buffered_ = 0;  ///< bytes in the partial block
    uint64_t                length_   = 0;  ///< total bytes hashed
};

///-----------------------------------------------------------------------------
/// @brief   HMAC-SHA256 with the key prepared once, for repeated use.
///
class hmac_sha256
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Prepare a key of any length
    hmac_sha256 ( const uint8_t *key, size_t len );
    /// @brief Wipe the prepared key
    ~hmac_sha256 ();

    /// @brief Compute the HMAC of a message
    digest compute ( const uint8_t *data, size_t len ) const;

    /// @brief Compute HMAC-SHA256 in one call
    static digest mac ( const uint8_t *key, size_t key_len, const uint8_t *data, size_t len );

    private:
    //-------------------------------------------------------------------------

    sha256 inner_;      ///< hash state after the inner padded key
    sha256 outer_;      ///< hash state after the outer padded key
};

/// @brief Derive out_len bytes from a password with PBKDF2-HMAC-SHA256
void pbkdf2_hmac_sha256 ( const uint8_t *password, size_t password_len,
                          const uint8_t *salt, size_t salt_len,
                          uint32_t iterations, uint8_t *out, size_t out_len );

/// @brief Compare two buffers in time that doesn't depend on where they differ
bool constant_time_equal ( const uint8_t *a, const uint8_t *b, size_t len ) noexcept;

/// @brief Overwrite memory with zeros in a way the compiler won't remove
void secure_wipe ( void *data, size_t len ) noexcept;

}

}
