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

#include "prime_hmac_authenticator.h"

#include <array>
#include <cstring>

using namespace prime;

namespace
{

const char SALT[] = "prime.hmac.v1";    ///< fixed salt; every node must derive the same key from the same token

}

///-----------------------------------------------------------------------------
///
hmac_authenticator::hmac_authenticator
(
    std::string token       ///< token shared by every node that should trust each other
)
{
    std::array<uint8_t, 32> key{};

    crypto::pbkdf2_hmac_sha256(reinterpret_cast<const uint8_t*>(token.data()), token.size(),
                               reinterpret_cast<const uint8_t*>(SALT), sizeof(SALT) - 1,
                               iterations, key.data(), key.size());

    mac_ = std::make_unique<crypto::hmac_sha256>(key.data(), key.size());

    crypto::secure_wipe(key.data(), key.size());
    crypto::secure_wipe(&token[0], token.size());
}

///-----------------------------------------------------------------------------
///
size_t hmac_authenticator::code_size
()
const noexcept
{
    return code_bytes;
}

///-----------------------------------------------------------------------------
///
bool hmac_authenticator::sign
(
    const uint8_t *frame,   ///< frame bytes
    size_t len,             ///< frame length
    uint8_t *code           ///< receives code_size() bytes
)
noexcept
{
    crypto::digest full = mac_->compute(frame, len);
    std::memcpy(code, full.data(), code_bytes);
    crypto::secure_wipe(full.data(), full.size());
    return true;
}

///-----------------------------------------------------------------------------
///
bool hmac_authenticator::verify
(
    const uint8_t *frame,   ///< frame bytes
    size_t len,             ///< frame length
    const uint8_t *code     ///< code_size() bytes to check
)
noexcept
{
    crypto::digest full = mac_->compute(frame, len);
    const bool match = crypto::constant_time_equal(full.data(), code, code_bytes);
    crypto::secure_wipe(full.data(), full.size());
    return match;
}
