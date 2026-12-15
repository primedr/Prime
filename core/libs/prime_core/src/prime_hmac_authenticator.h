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

#include "prime_services.h"
#include "prime_crypto.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace prime
{

///-----------------------------------------------------------------------------
/// @brief   Ready-made authenticator using a shared token.
///
/// Every node that should trust the others is given the same token. The token
/// is turned into a 32-byte key once, with PBKDF2-HMAC-SHA256 (200,000
/// iterations), and each frame is signed with HMAC-SHA256 truncated to 16
/// bytes. Because the code depends on each frame's contents, someone who sees
/// a frame can't use its code on a frame of their own, and can't learn the
/// token from it. The token is never sent and is wiped after the key is made.
///
/// This authenticates frames; it does not hide them. Use an encrypted
/// transport if frame contents must be private. Use a long random token:
/// a short one can be guessed by trying many values against a captured frame.
///
class hmac_authenticator final : public authenticator
{
    public:
    //-------------------------------------------------------------------------

    static constexpr uint32_t iterations = 200'000;     ///< PBKDF2 iterations used to derive the key
    static constexpr size_t   code_bytes = 16;          ///< bytes of HMAC-SHA256 appended to each frame

    /// @brief Derive the key from a token (takes a fraction of a second, once)
    explicit hmac_authenticator ( std::string token );

    /// @brief Number of code bytes appended to every frame
    size_t code_size () const noexcept override;
    /// @brief Write the truncated HMAC of the frame into code
    bool sign ( const uint8_t *frame, size_t len, uint8_t *code ) noexcept override;
    /// @brief True if code matches the frame's truncated HMAC (compared in constant time)
    bool verify ( const uint8_t *frame, size_t len, const uint8_t *code ) noexcept override;

    private:
    //-------------------------------------------------------------------------

    std::unique_ptr<crypto::hmac_sha256> mac_;  ///< HMAC prepared with the derived key
};

}
