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

#include "prime_frame.h"
#include "prime_cbor.h"
#include "prime_codec.h"
#include "prime_json.h"

#include <utility>

using namespace prime;
using namespace prime::detail;

namespace
{

///-----------------------------------------------------------------------------
/// Write a 64-bit number as 8 big-endian bytes, so it survives JSON unchanged.
///
value u64_bytes
(
    uint64_t v      ///< number to write
)
{
    value::bytes_t be(8);

    for ( int k = 0; k < 8; ++k )
        be[k] = static_cast<uint8_t>(v >> (56 - 8 * k));

    return value(std::move(be));
}

///-----------------------------------------------------------------------------
/// Read a 64-bit number written by u64_bytes.
///
bool read_u64
(
    const value *field,     ///< envelope field (may be null)
    uint64_t &out           ///< receives the number
)
{
    const value::bytes_t *be = field ? field->get_bytes() : nullptr;

    if ( !be || be->size() != 8 )
        return false;

    out = 0;

    for ( uint8_t b : *be )
        out = (out << 8) | b;

    return true;
}

}

///-----------------------------------------------------------------------------
///
bool frame::envelope
(
    const package &pkg,         ///< package to describe
    const std::string &to,      ///< addressed node, or empty
    value &out                  ///< receives the envelope
)
{
    const pkg_header &hdr = pkg.header();

    out = value::map();
    out["o"] = hdr.origin;
    out["r"] = u64_bytes(hdr.run);
    out["i"] = u64_bytes(hdr.id);
    out["t"] = static_cast<int64_t>(hdr.timestamp_us);
    out["c"] = hdr.carrier;
    out["p"] = hdr.topic;

    const uint8_t sent_flags = hdr.flags & pkg_flag::SYNC_REPLY;   // LATE is decided by each receiver

    if ( sent_flags )
        out["f"] = static_cast<int>(sent_flags);

    if ( !to.empty() )
        out["to"] = to;

    if ( pkg.is_empty() )
        return true;

    const codec *cd = codec_registry::instance().find(hdr.type);

    if ( !cd || !cd->encode )
        return false;

    value payload;

    if ( !cd->encode(pkg.payload_, payload) )
        return false;

    out["w"] = cd->wire_name;
    out["v"] = static_cast<int64_t>(cd->version);
    out["d"] = std::move(payload);
    return true;
}

///-----------------------------------------------------------------------------
///
bool frame::encode
(
    const value &envelope,          ///< envelope to send
    frame_encoding enc,             ///< encoding to use
    authenticator *auth,            ///< signs the frame, or null
    std::vector<uint8_t> &out       ///< receives the frame
)
{
    out.clear();
    out.push_back(MAGIC_0);
    out.push_back(MAGIC_1);
    out.push_back(VERSION);
    out.push_back(static_cast<uint8_t>(enc));

    if ( enc == frame_encoding::JSON )
    {
        const std::string text = json::encode(envelope);
        out.insert(out.end(), text.begin(), text.end());
    }
    else
    {
        cbor::encode(envelope, out);
    }

    if ( auth )
    {
        const size_t body = out.size();
        out.resize(body + auth->code_size());

        if ( !auth->sign(out.data(), body, out.data() + body) )
            return false;
    }

    return true;
}

///-----------------------------------------------------------------------------
///
frame_status frame::decode
(
    const uint8_t *data,            ///< frame bytes
    size_t len,                     ///< frame length
    authenticator *auth,            ///< checks the code, or null
    const decode_limits &limits,    ///< limits for the body
    value &envelope                 ///< receives the envelope
)
{
    if ( len < PREFIX || data[0] != MAGIC_0 || data[1] != MAGIC_1 || data[2] != VERSION )
        return frame_status::BAD_PREFIX;

    const uint8_t enc = data[3];

    if ( enc != static_cast<uint8_t>(frame_encoding::CBOR) && enc != static_cast<uint8_t>(frame_encoding::JSON) )
        return frame_status::UNKNOWN_ENCODING;

    size_t body_end = len;

    if ( auth )
    {
        const size_t code = auth->code_size();

        if ( len < PREFIX + code )
            return frame_status::AUTH_FAILED;

        body_end = len - code;

        if ( !auth->verify(data, body_end, data + body_end) )
            return frame_status::AUTH_FAILED;
    }

    const uint8_t *body = data + PREFIX;
    const size_t   size = body_end - PREFIX;

    std::optional<value> decoded = ( enc == static_cast<uint8_t>(frame_encoding::JSON) )
                                 ? json::decode(body, size, limits)
                                 : cbor::decode(body, size, limits);

    if ( !decoded || !decoded->is_map() )
        return frame_status::DECODE_FAILED;

    envelope = std::move(*decoded);
    return frame_status::OK;
}

///-----------------------------------------------------------------------------
///
frame_status frame::open
(
    const value &envelope,          ///< decoded envelope
    package &out,                   ///< receives the package
    std::string &to                 ///< receives the addressed node, or empty
)
{
    const std::string *origin  = envelope.find("o") ? envelope.find("o")->get_string() : nullptr;
    const std::string *carrier = envelope.find("c") ? envelope.find("c")->get_string() : nullptr;
    const std::string *topic   = envelope.find("p") ? envelope.find("p")->get_string() : nullptr;
    const value *time          = envelope.find("t");

    uint64_t run = 0, id = 0;

    if ( !origin || !carrier || !topic || !time || !time->is_int() || time->as_int() < 0 ||
         !read_u64(envelope.find("r"), run) || !read_u64(envelope.find("i"), id) )
    {
        return frame_status::DECODE_FAILED;
    }

    const uint64_t timestamp_us = static_cast<uint64_t>(time->as_int());

    pkg_header hdr(timestamp_format(timestamp_us), delivery::DISPATCH, delivery::DISPATCH, *topic, *carrier);
    hdr.timestamp_us = timestamp_us;
    hdr.origin       = *origin;
    hdr.run          = run;
    hdr.id           = id;

    if ( const value *flags = envelope.find("f") )
    {
        if ( !flags->is_int() )
            return frame_status::DECODE_FAILED;

        hdr.flags = static_cast<uint8_t>(flags->as_int()) & pkg_flag::SYNC_REPLY;
    }

    to.clear();

    if ( const value *addressed = envelope.find("to") )
    {
        if ( !addressed->is_string() )
            return frame_status::DECODE_FAILED;

        to = addressed->as_string();
    }

    const value *wire = envelope.find("w");

    if ( !wire )
    {
        out = package(std::move(hdr));      // empty payload
        return frame_status::OK;
    }

    const value *payload = envelope.find("d");
    const value *version = envelope.find("v");

    if ( !wire->is_string() || !payload || (version && !version->is_int()) )
        return frame_status::DECODE_FAILED;

    const codec *cd = codec_registry::instance().find(wire->as_string());

    if ( !cd || !cd->decode )
        return frame_status::NO_CODEC;

    prime::any decoded;
    const uint32_t ver = version ? static_cast<uint32_t>(version->as_int()) : 1;

    if ( !cd->decode(*payload, ver, decoded) )
        return frame_status::DECODE_FAILED;

    hdr.type = cd->token;
    out = package(std::move(hdr), std::move(decoded), package::erased_t{});
    return frame_status::OK;
}

///-----------------------------------------------------------------------------
///
const char* frame::reason
(
    frame_status status     ///< status to name
)
noexcept
{
    switch ( status )
    {
        case frame_status::OK:               return "ok";
        case frame_status::BAD_PREFIX:       return "bad_prefix";
        case frame_status::UNKNOWN_ENCODING: return "unknown_encoding";
        case frame_status::AUTH_FAILED:      return "auth_failed";
        case frame_status::DECODE_FAILED:    return "decode_failed";
        case frame_status::NO_CODEC:         return "no_codec";
    }

    return "unknown";
}
