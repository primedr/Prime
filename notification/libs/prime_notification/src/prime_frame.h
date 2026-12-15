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

#include "prime_package.h"
#include "prime_services.h"
#include "prime_value.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace prime
{

namespace detail
{

/// @brief Outcome of turning bytes from the network into a package
enum class frame_status : uint8_t
{
    OK,                 ///< frame accepted
    BAD_PREFIX,         ///< not a Prime frame, or an unsupported format version
    UNKNOWN_ENCODING,   ///< encoding id this node doesn't know
    AUTH_FAILED,        ///< authentication code missing or wrong
    DECODE_FAILED,      ///< body malformed, beyond the decode limits, or missing required fields
    NO_CODEC            ///< payload type this node has no codec for
};

///-----------------------------------------------------------------------------
/// @brief   Converts packages to and from frames, the bytes sent over a transport.
///
/// A frame is a 4-byte prefix ("PR", format version, encoding id), the envelope
/// encoded as CBOR or JSON, and the authentication code if the transport has
/// an authenticator. The envelope is a prime::value map:
///
///   o origin   r run (8 bytes)   i id (8 bytes)   t timestamp (µs)   c carrier   p topic
///   f flags    w payload wire name   v codec version   d payload   to addressed node
///
/// Unknown envelope keys are ignored, so newer versions can add fields.
///
struct frame
{
    static constexpr uint8_t MAGIC_0 = 'P';     ///< first prefix byte
    static constexpr uint8_t MAGIC_1 = 'R';     ///< second prefix byte
    static constexpr uint8_t VERSION = 1;       ///< current frame format version
    static constexpr size_t  PREFIX  = 4;       ///< prefix length in bytes

    /// @brief Build the envelope for a package; false if its payload type has no codec
    static bool envelope ( const package &pkg, const std::string &to, value &out );
    /// @brief Encode an envelope as a frame, signing it if an authenticator is given; false if signing refused
    static bool encode ( const value &envelope, frame_encoding enc, authenticator *auth, std::vector<uint8_t> &out );
    /// @brief Check and decode a frame into its envelope
    static frame_status decode ( const uint8_t *data, size_t len, authenticator *auth,
                                 const decode_limits &limits, value &envelope );
    /// @brief Turn an envelope into a package, decoding the payload with its codec; to receives the addressed node
    static frame_status open ( const value &envelope, package &out, std::string &to );
    /// @brief Short name of a status, used as the reason in events
    static const char* reason ( frame_status status ) noexcept;
};

}

}
