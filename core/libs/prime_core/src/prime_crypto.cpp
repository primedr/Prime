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

#include "prime_crypto.h"

#include <algorithm>
#include <cstring>
#include <vector>

using namespace prime;
using namespace prime::crypto;

namespace
{

/// SHA-256 round constants (FIPS 180-4 section 4.2.2)
constexpr uint32_t K[64] =
{
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

///-----------------------------------------------------------------------------
/// Rotate right.
///
constexpr uint32_t rotr
(
    uint32_t x,     ///< value
    int n           ///< bits
)
{
    return (x >> n) | (x << (32 - n));
}

}

///-----------------------------------------------------------------------------
///
sha256::sha256
()
{
    reset();
}

///-----------------------------------------------------------------------------
///
void sha256::reset
()
{
    // Initial hash value (FIPS 180-4 section 5.3.3)
    state_ = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    buffered_ = 0;
    length_   = 0;
}

///-----------------------------------------------------------------------------
///
void sha256::compress
(
    const uint8_t *block    ///< 64 bytes
)
{
    uint32_t w[64];

    for ( int t = 0; t < 16; ++t )
    {
        w[t] = (uint32_t(block[t * 4]) << 24) | (uint32_t(block[t * 4 + 1]) << 16) |
               (uint32_t(block[t * 4 + 2]) << 8) | uint32_t(block[t * 4 + 3]);
    }

    for ( int t = 16; t < 64; ++t )
    {
        const uint32_t s0 = rotr(w[t - 15], 7) ^ rotr(w[t - 15], 18) ^ (w[t - 15] >> 3);
        const uint32_t s1 = rotr(w[t - 2], 17) ^ rotr(w[t - 2], 19) ^ (w[t - 2] >> 10);
        w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }

    uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];

    for ( int t = 0; t < 64; ++t )
    {
        const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t t1 = h + S1 + ch + K[t] + w[t];
        const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = S0 + mj;

        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
    state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;

    secure_wipe(w, sizeof(w));
}

///-----------------------------------------------------------------------------
///
void sha256::update
(
    const uint8_t *data,    ///< bytes to add
    size_t len              ///< number of bytes
)
{
    length_ += len;

    if ( buffered_ > 0 )
    {
        const size_t take = std::min(len, buffer_.size() - buffered_);
        std::memcpy(buffer_.data() + buffered_, data, take);
        buffered_ += take;
        data += take;
        len  -= take;

        if ( buffered_ < buffer_.size() )
            return;

        compress(buffer_.data());
        buffered_ = 0;
    }

    while ( len >= 64 )
    {
        compress(data);
        data += 64;
        len  -= 64;
    }

    if ( len > 0 )
    {
        std::memcpy(buffer_.data(), data, len);
        buffered_ = len;
    }
}

///-----------------------------------------------------------------------------
///
digest sha256::finish
()
{
    const uint64_t bits = length_ * 8;

    // Padding: 0x80, zeros, then the 64-bit big-endian bit length
    const uint8_t one = 0x80;
    update(&one, 1);

    const uint8_t zero = 0;
    while ( buffered_ != 56 )
        update(&zero, 1);

    uint8_t len_be[8];
    for ( int k = 0; k < 8; ++k )
        len_be[k] = static_cast<uint8_t>(bits >> (56 - 8 * k));

    update(len_be, 8);

    digest out;
    for ( int k = 0; k < 8; ++k )
    {
        out[k * 4]     = static_cast<uint8_t>(state_[k] >> 24);
        out[k * 4 + 1] = static_cast<uint8_t>(state_[k] >> 16);
        out[k * 4 + 2] = static_cast<uint8_t>(state_[k] >> 8);
        out[k * 4 + 3] = static_cast<uint8_t>(state_[k]);
    }

    return out;
}

///-----------------------------------------------------------------------------
///
digest sha256::hash
(
    const uint8_t *data,    ///< bytes to hash
    size_t len              ///< number of bytes
)
{
    sha256 h;
    h.update(data, len);
    return h.finish();
}

///-----------------------------------------------------------------------------
///
hmac_sha256::hmac_sha256
(
    const uint8_t *key,     ///< key bytes
    size_t len              ///< key length
)
{
    uint8_t block[64] = {};

    // Keys longer than the block are hashed first (RFC 2104 section 2)
    if ( len > sizeof(block) )
    {
        const digest hashed = sha256::hash(key, len);
        std::memcpy(block, hashed.data(), hashed.size());
    }
    else if ( len > 0 )
    {
        std::memcpy(block, key, len);
    }

    uint8_t pad[64];

    for ( size_t k = 0; k < sizeof(pad); ++k ) pad[k] = block[k] ^ 0x36;
    inner_.update(pad, sizeof(pad));

    for ( size_t k = 0; k < sizeof(pad); ++k ) pad[k] = block[k] ^ 0x5c;
    outer_.update(pad, sizeof(pad));

    secure_wipe(block, sizeof(block));
    secure_wipe(pad, sizeof(pad));
}

///-----------------------------------------------------------------------------
///
hmac_sha256::~hmac_sha256
()
{
    secure_wipe(&inner_, sizeof(inner_));
    secure_wipe(&outer_, sizeof(outer_));
}

///-----------------------------------------------------------------------------
///
digest hmac_sha256::compute
(
    const uint8_t *data,    ///< message bytes
    size_t len              ///< message length
)
const
{
    sha256 inner = inner_;
    inner.update(data, len);
    digest inner_digest = inner.finish();

    sha256 outer = outer_;
    outer.update(inner_digest.data(), inner_digest.size());
    digest result = outer.finish();

    secure_wipe(inner_digest.data(), inner_digest.size());
    return result;
}

///-----------------------------------------------------------------------------
///
digest hmac_sha256::mac
(
    const uint8_t *key,     ///< key bytes
    size_t key_len,         ///< key length
    const uint8_t *data,    ///< message bytes
    size_t len              ///< message length
)
{
    return hmac_sha256(key, key_len).compute(data, len);
}

///-----------------------------------------------------------------------------
///
void prime::crypto::pbkdf2_hmac_sha256
(
    const uint8_t *password,    ///< password bytes
    size_t password_len,        ///< password length
    const uint8_t *salt,        ///< salt bytes
    size_t salt_len,            ///< salt length
    uint32_t iterations,        ///< iteration count (at least 1)
    uint8_t *out,               ///< receives the derived key
    size_t out_len              ///< derived key length
)
{
    const hmac_sha256 prf(password, password_len);
    uint32_t block_index = 1;

    while ( out_len > 0 )
    {
        // U1 = PRF(password, salt || INT(i))
        uint8_t index_be[4] = { static_cast<uint8_t>(block_index >> 24), static_cast<uint8_t>(block_index >> 16),
                                static_cast<uint8_t>(block_index >> 8),  static_cast<uint8_t>(block_index) };

        std::vector<uint8_t> first(salt, salt + salt_len);
        first.insert(first.end(), index_be, index_be + 4);

        digest u = prf.compute(first.data(), first.size());
        digest t = u;

        for ( uint32_t k = 1; k < iterations; ++k )
        {
            u = prf.compute(u.data(), u.size());

            for ( size_t b = 0; b < t.size(); ++b )
                t[b] ^= u[b];
        }

        const size_t take = std::min(out_len, t.size());
        std::memcpy(out, t.data(), take);
        out     += take;
        out_len -= take;
        ++block_index;

        secure_wipe(u.data(), u.size());
        secure_wipe(t.data(), t.size());
    }
}

///-----------------------------------------------------------------------------
///
bool prime::crypto::constant_time_equal
(
    const uint8_t *a,       ///< first buffer
    const uint8_t *b,       ///< second buffer
    size_t len              ///< bytes to compare
)
noexcept
{
    uint8_t diff = 0;

    for ( size_t k = 0; k < len; ++k )
        diff |= static_cast<uint8_t>(a[k] ^ b[k]);

    return diff == 0;
}

///-----------------------------------------------------------------------------
///
void prime::crypto::secure_wipe
(
    void *data,             ///< memory to clear
    size_t len              ///< bytes to clear
)
noexcept
{
    volatile uint8_t *p = static_cast<volatile uint8_t*>(data);

    while ( len-- > 0 )
        *p++ = 0;
}
