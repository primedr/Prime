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

#include "prime_json.h"

#include <algorithm>
#include <cerrno>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

using namespace prime;

namespace
{

constexpr int64_t SAFE_INTEGER = 9007199254740992LL;    ///< 2^53: integers beyond this are written as {"$i":...}

const char BASE64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

///-----------------------------------------------------------------------------
/// Encode bytes as standard base64 with padding.
///
std::string base64_encode
(
    const value::bytes_t &bytes     ///< bytes to encode
)
{
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);

    size_t i = 0;

    for ( ; i + 2 < bytes.size(); i += 3 )
    {
        const uint32_t n = (uint32_t(bytes[i]) << 16) | (uint32_t(bytes[i + 1]) << 8) | bytes[i + 2];
        out += BASE64[(n >> 18) & 63];
        out += BASE64[(n >> 12) & 63];
        out += BASE64[(n >> 6) & 63];
        out += BASE64[n & 63];
    }

    if ( i + 1 == bytes.size() )
    {
        const uint32_t n = uint32_t(bytes[i]) << 16;
        out += BASE64[(n >> 18) & 63];
        out += BASE64[(n >> 12) & 63];
        out += "==";
    }
    else if ( i + 2 == bytes.size() )
    {
        const uint32_t n = (uint32_t(bytes[i]) << 16) | (uint32_t(bytes[i + 1]) << 8);
        out += BASE64[(n >> 18) & 63];
        out += BASE64[(n >> 12) & 63];
        out += BASE64[(n >> 6) & 63];
        out += '=';
    }

    return out;
}

///-----------------------------------------------------------------------------
/// Decode standard base64 with padding; returns false if malformed.
///
bool base64_decode
(
    const std::string &text,        ///< base64 text
    value::bytes_t &out             ///< receives the bytes
)
{
    if ( text.size() % 4 != 0 )
        return false;

    auto sextet = [](char c) -> int
    {
        if ( c >= 'A' && c <= 'Z' ) return c - 'A';
        if ( c >= 'a' && c <= 'z' ) return c - 'a' + 26;
        if ( c >= '0' && c <= '9' ) return c - '0' + 52;
        if ( c == '+' ) return 62;
        if ( c == '/' ) return 63;
        return -1;
    };

    out.clear();
    out.reserve(text.size() / 4 * 3);

    for ( size_t i = 0; i < text.size(); i += 4 )
    {
        const bool last = ( i + 4 == text.size() );
        const int a = sextet(text[i]);
        const int b = sextet(text[i + 1]);
        const int c = ( last && text[i + 2] == '=' ) ? -2 : sextet(text[i + 2]);
        const int d = ( last && text[i + 3] == '=' ) ? -2 : sextet(text[i + 3]);

        if ( a < 0 || b < 0 || c == -1 || d == -1 || (c == -2 && d != -2) )
            return false;

        out.push_back(static_cast<uint8_t>((a << 2) | (b >> 4)));

        if ( c >= 0 ) out.push_back(static_cast<uint8_t>(((b & 15) << 4) | (c >> 2)));
        if ( d >= 0 ) out.push_back(static_cast<uint8_t>(((c & 3) << 6) | d));
    }

    return true;
}

///-----------------------------------------------------------------------------
/// Write a JSON string literal.
///
void put_string
(
    std::string &out,           ///< output text
    const std::string &s        ///< string to write
)
{
    static const char HEX[] = "0123456789abcdef";

    out += '"';

    for ( unsigned char c : s )
    {
        switch ( c )
        {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if ( c < 0x20 )
                {
                    out += "\\u00";
                    out += HEX[c >> 4];
                    out += HEX[c & 15];
                }
                else
                {
                    out += static_cast<char>(c);
                }
        }
    }

    out += '"';
}

///-----------------------------------------------------------------------------
/// Read a JSON real. Uses strtod rather than a stream: libc++ streams refuse
/// subnormal values (strtod reports them as ERANGE), which are valid reals.
/// Underflow is accepted (the result is the nearest subnormal or zero);
/// overflow is refused. The text only ever holds '.', never a locale's comma.
///
bool parse_real
(
    const std::string &token,   ///< number text: digits, sign, '.', exponent
    double &out                 ///< receives the value
)
{
    std::string text(token);

    const char point = std::localeconv()->decimal_point[0];
    if ( point != '.' )
        std::replace(text.begin(), text.end(), '.', point);

    errno = 0;
    char *end = nullptr;
    const double d = std::strtod(text.c_str(), &end);

    if ( end != text.c_str() + text.size() )
        return false;

    if ( errno == ERANGE && std::isinf(d) )
        return false;

    out = d;
    return true;
}

///-----------------------------------------------------------------------------
/// Write a finite double in the shortest form that reads back exactly, always marked as a real.
///
void put_real
(
    std::string &out,           ///< output text
    double d                    ///< value to write
)
{
    if ( std::isnan(d) )
    {
        out += "{\"$f\":\"nan\"}";
        return;
    }

    if ( std::isinf(d) )
    {
        out += d > 0 ? "{\"$f\":\"inf\"}" : "{\"$f\":\"-inf\"}";
        return;
    }

    std::string text;

    for ( int precision = 15; precision <= 17; ++precision )
    {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os << std::setprecision(precision) << d;
        text = os.str();

        double back = 0;

        if ( parse_real(text, back) && back == d )
            break;
    }

    if ( text.find_first_of(".eE") == std::string::npos )
        text += ".0";

    out += text;
}

///-----------------------------------------------------------------------------
/// Write the JSON text for a value.
///
void put_value
(
    std::string &out,           ///< output text
    const value &val            ///< value to write
)
{
    switch ( val.type() )
    {
        case value::kind::NUL:
            out += "null";
            break;

        case value::kind::BOOLEAN:
            out += val.as_bool() ? "true" : "false";
            break;

        case value::kind::INTEGER:
        {
            const int64_t i = val.as_int();

            if ( i > SAFE_INTEGER || i < -SAFE_INTEGER )
            {
                out += "{\"$i\":\"";
                out += std::to_string(i);
                out += "\"}";
            }
            else
            {
                out += std::to_string(i);
            }
            break;
        }

        case value::kind::REAL:
            put_real(out, val.as_real());
            break;

        case value::kind::STRING:
            put_string(out, val.as_string());
            break;

        case value::kind::BYTES:
            out += "{\"$b\":\"";
            out += base64_encode(val.as_bytes());
            out += "\"}";
            break;

        case value::kind::ARRAY:
        {
            out += '[';
            bool first = true;

            for ( const auto &item : val.as_array() )
            {
                if ( !first ) out += ',';
                first = false;
                put_value(out, item);
            }

            out += ']';
            break;
        }

        case value::kind::MAP:
        {
            out += '{';
            bool first = true;

            for ( const auto &entry : val.as_map() )
            {
                if ( !first ) out += ',';
                first = false;
                put_string(out, ( !entry.first.empty() && entry.first[0] == '$' ) ? "$" + entry.first : entry.first);
                out += ':';
                put_value(out, entry.second);
            }

            out += '}';
            break;
        }
    }
}

///-----------------------------------------------------------------------------
/// Parses JSON text, checking limits as it goes.
///
class parser
{
    public:
    //-------------------------------------------------------------------------

    /// @brief Construct over text
    parser ( const char *text, size_t len, const decode_limits &limits )
    : text_(text), len_(len), limits_(limits) {}

    /// @brief Parse the next value
    std::optional<value> item ( size_t depth );
    /// @brief Skip whitespace; true if the whole text has been consumed
    bool finished () { skip_space(); return pos_ == len_; }
    /// @brief Description of the first error found
    const std::string& error () const { return error_; }

    private:
    //-------------------------------------------------------------------------

    /// @brief Record an error and return nothing
    std::optional<value> fail ( const char *what );
    /// @brief Skip JSON whitespace
    void skip_space ();
    /// @brief Match a literal word such as true
    bool literal ( const char *word );
    /// @brief Parse a string literal into out
    bool string ( std::string &out );
    /// @brief Parse four hex digits of a \u escape
    bool hex4 ( uint32_t &code );
    /// @brief Parse a number
    std::optional<value> number ();
    /// @brief Parse an object, turning the special one-key forms back into values
    std::optional<value> object ( size_t depth );
    /// @brief Parse an array
    std::optional<value> array ( size_t depth );

    const char          *text_;         ///< input
    size_t               len_;          ///< input length
    size_t               pos_ = 0;      ///< read position
    const decode_limits &limits_;       ///< limits to enforce
    std::string          error_;        ///< first error found
    size_t               count_ = 0;    ///< values parsed so far (max_total_items)
};

///-----------------------------------------------------------------------------
///
std::optional<value> parser::fail
(
    const char *what    ///< error description
)
{
    if ( error_.empty() )
        error_ = what;

    return std::nullopt;
}

///-----------------------------------------------------------------------------
///
void parser::skip_space
()
{
    while ( pos_ < len_ && (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n' || text_[pos_] == '\r') )
        ++pos_;
}

///-----------------------------------------------------------------------------
///
bool parser::literal
(
    const char *word    ///< literal to match
)
{
    const size_t n = std::char_traits<char>::length(word);

    if ( len_ - pos_ < n || std::char_traits<char>::compare(text_ + pos_, word, n) != 0 )
        return false;

    pos_ += n;
    return true;
}

///-----------------------------------------------------------------------------
///
bool parser::hex4
(
    uint32_t &code      ///< receives the code unit
)
{
    if ( len_ - pos_ < 4 )
        return false;

    code = 0;

    for ( int k = 0; k < 4; ++k )
    {
        const char c = text_[pos_++];
        code <<= 4;

        if ( c >= '0' && c <= '9' )      code |= static_cast<uint32_t>(c - '0');
        else if ( c >= 'a' && c <= 'f' ) code |= static_cast<uint32_t>(c - 'a' + 10);
        else if ( c >= 'A' && c <= 'F' ) code |= static_cast<uint32_t>(c - 'A' + 10);
        else return false;
    }

    return true;
}

///-----------------------------------------------------------------------------
///
bool parser::string
(
    std::string &out    ///< receives the decoded string
)
{
    ++pos_;     // opening quote
    out.clear();

    while ( true )
    {
        if ( pos_ >= len_ )
        {
            fail("json: unterminated string");
            return false;
        }

        // Copy the run of plain characters up to the next quote, backslash or control character
        const size_t start = pos_;

        while ( pos_ < len_ && text_[pos_] != '"' && text_[pos_] != '\\' && static_cast<unsigned char>(text_[pos_]) >= 0x20 )
            ++pos_;

        if ( !prime::detail::utf8_valid(text_ + start, pos_ - start) )
        {
            fail("json: invalid UTF-8 in string");
            return false;
        }

        out.append(text_ + start, pos_ - start);

        if ( out.size() > limits_.max_string )
        {
            fail("json: string longer than the limit");
            return false;
        }

        if ( pos_ >= len_ )
            continue;   // reports unterminated string

        const char c = text_[pos_];

        if ( c == '"' )
        {
            ++pos_;
            return true;
        }

        if ( c != '\\' )
        {
            fail("json: control character in string");
            return false;
        }

        ++pos_;

        if ( pos_ >= len_ )
            continue;

        switch ( text_[pos_++] )
        {
            case '"':  out += '"';  break;
            case '\\': out += '\\'; break;
            case '/':  out += '/';  break;
            case 'b':  out += '\b'; break;
            case 'f':  out += '\f'; break;
            case 'n':  out += '\n'; break;
            case 'r':  out += '\r'; break;
            case 't':  out += '\t'; break;
            case 'u':
            {
                uint32_t cp = 0;

                if ( !hex4(cp) )
                {
                    fail("json: bad \\u escape");
                    return false;
                }

                if ( cp >= 0xD800 && cp <= 0xDBFF )             // high surrogate: needs a low surrogate
                {
                    uint32_t low = 0;

                    if ( !literal("\\u") || !hex4(low) || low < 0xDC00 || low > 0xDFFF )
                    {
                        fail("json: unpaired surrogate");
                        return false;
                    }

                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                }
                else if ( cp >= 0xDC00 && cp <= 0xDFFF )
                {
                    fail("json: unpaired surrogate");
                    return false;
                }

                if ( cp < 0x80 )
                {
                    out += static_cast<char>(cp);
                }
                else if ( cp < 0x800 )
                {
                    out += static_cast<char>(0xC0 | (cp >> 6));
                    out += static_cast<char>(0x80 | (cp & 0x3F));
                }
                else if ( cp < 0x10000 )
                {
                    out += static_cast<char>(0xE0 | (cp >> 12));
                    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (cp & 0x3F));
                }
                else
                {
                    out += static_cast<char>(0xF0 | (cp >> 18));
                    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (cp & 0x3F));
                }
                break;
            }
            default:
                fail("json: unknown escape");
                return false;
        }
    }
}

///-----------------------------------------------------------------------------
///
std::optional<value> parser::number
()
{
    const size_t start = pos_;
    bool is_real = false;

    if ( text_[pos_] == '-' ) ++pos_;

    if ( pos_ >= len_ || !(text_[pos_] >= '0' && text_[pos_] <= '9') )
        return fail("json: bad number");

    if ( text_[pos_] == '0' )
        ++pos_;
    else
        while ( pos_ < len_ && text_[pos_] >= '0' && text_[pos_] <= '9' ) ++pos_;

    if ( pos_ < len_ && text_[pos_] == '.' )
    {
        is_real = true;
        ++pos_;
        if ( pos_ >= len_ || !(text_[pos_] >= '0' && text_[pos_] <= '9') )
            return fail("json: bad number");
        while ( pos_ < len_ && text_[pos_] >= '0' && text_[pos_] <= '9' ) ++pos_;
    }

    if ( pos_ < len_ && (text_[pos_] == 'e' || text_[pos_] == 'E') )
    {
        is_real = true;
        ++pos_;
        if ( pos_ < len_ && (text_[pos_] == '+' || text_[pos_] == '-') ) ++pos_;
        if ( pos_ >= len_ || !(text_[pos_] >= '0' && text_[pos_] <= '9') )
            return fail("json: bad number");
        while ( pos_ < len_ && text_[pos_] >= '0' && text_[pos_] <= '9' ) ++pos_;
    }

    const std::string token(text_ + start, pos_ - start);

    if ( is_real )
    {
        double d = 0;

        if ( !parse_real(token, d) )
            return fail("json: number out of range");

        return value(d);
    }

    // Integer: accumulate with overflow checks
    const bool negative = token[0] == '-';
    uint64_t magnitude = 0;

    for ( size_t k = negative ? 1 : 0; k < token.size(); ++k )
    {
        const uint64_t digit = static_cast<uint64_t>(token[k] - '0');

        if ( magnitude > (std::numeric_limits<uint64_t>::max() - digit) / 10 )
            return fail("json: integer out of range");

        magnitude = magnitude * 10 + digit;
    }

    const uint64_t limit = static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + (negative ? 1 : 0);

    if ( magnitude > limit )
        return fail("json: integer out of range");

    if ( negative )
        return value( magnitude == limit ? std::numeric_limits<int64_t>::min() : -static_cast<int64_t>(magnitude) );

    return value(static_cast<int64_t>(magnitude));
}

///-----------------------------------------------------------------------------
///
std::optional<value> parser::array
(
    size_t depth        ///< current nesting depth
)
{
    ++pos_;     // '['
    value::array_t items;
    skip_space();

    if ( pos_ < len_ && text_[pos_] == ']' )
    {
        ++pos_;
        return value(std::move(items));
    }

    while ( true )
    {
        if ( items.size() >= limits_.max_items )
            return fail("json: array has more items than the limit");

        auto element = item(depth + 1);
        if ( !element ) return std::nullopt;
        items.push_back(std::move(*element));

        skip_space();

        if ( pos_ < len_ && text_[pos_] == ',' ) { ++pos_; continue; }
        if ( pos_ < len_ && text_[pos_] == ']' ) { ++pos_; return value(std::move(items)); }

        return fail("json: expected ',' or ']'");
    }
}

///-----------------------------------------------------------------------------
///
std::optional<value> parser::object
(
    size_t depth        ///< current nesting depth
)
{
    ++pos_;     // '{'
    value::map_t entries;
    skip_space();

    if ( pos_ < len_ && text_[pos_] == '}' )
    {
        ++pos_;
        return value(std::move(entries));
    }

    std::string first_key;      // the key as written, to recognise the special forms

    while ( true )
    {
        if ( entries.size() >= limits_.max_items )
            return fail("json: object has more entries than the limit");

        skip_space();

        if ( pos_ >= len_ || text_[pos_] != '"' )
            return fail("json: expected a string key");

        std::string key;
        if ( !string(key) ) return std::nullopt;

        if ( entries.empty() )
            first_key = key;

        skip_space();

        if ( pos_ >= len_ || text_[pos_] != ':' )
            return fail("json: expected ':'");

        ++pos_;

        auto entry = item(depth + 1);
        if ( !entry ) return std::nullopt;

        // Keys written with a leading '$' had one '$' added by the encoder
        std::string name = ( !key.empty() && key[0] == '$' ) ? key.substr(1) : key;

        if ( !entries.emplace(std::move(name), std::move(*entry)).second )
            return fail("json: duplicate key");

        skip_space();

        if ( pos_ < len_ && text_[pos_] == ',' ) { ++pos_; continue; }
        if ( pos_ < len_ && text_[pos_] == '}' ) { ++pos_; break; }

        return fail("json: expected ',' or '}'");
    }

    // The special one-key forms {"$i":...}, {"$b":...} and {"$f":...}
    if ( entries.size() == 1 && (first_key == "$i" || first_key == "$b" || first_key == "$f") )
    {
        const std::string *text = entries.begin()->second.get_string();

        if ( !text )
            return fail("json: special form needs a string");

        if ( first_key == "$i" )
        {
            parser inner(text->data(), text->size(), limits_);
            auto number = ( !text->empty() ) ? inner.number() : std::nullopt;

            if ( !number || !number->is_int() || !inner.finished() )
                return fail("json: bad $i integer");

            return number;
        }

        if ( first_key == "$b" )
        {
            value::bytes_t bytes;

            if ( !base64_decode(*text, bytes) )
                return fail("json: bad $b base64");

            return value(std::move(bytes));
        }

        if ( *text == "inf" )  return value(std::numeric_limits<double>::infinity());
        if ( *text == "-inf" ) return value(-std::numeric_limits<double>::infinity());
        if ( *text == "nan" )  return value(std::numeric_limits<double>::quiet_NaN());

        return fail("json: bad $f value");
    }

    return value(std::move(entries));
}

///-----------------------------------------------------------------------------
///
std::optional<value> parser::item
(
    size_t depth        ///< current nesting depth
)
{
    if ( depth > limits_.max_depth )
        return fail("json: nesting deeper than the limit");

    if ( ++count_ > limits_.max_total_items )
        return fail("json: more values than the limit");

    skip_space();

    if ( pos_ >= len_ )
        return fail("json: unexpected end of input");

    switch ( text_[pos_] )
    {
        case '{': return object(depth);
        case '[': return array(depth);
        case '"':
        {
            std::string s;
            if ( !string(s) ) return std::nullopt;
            return value(std::move(s));
        }
        case 't': if ( literal("true") )  return value(true);  break;
        case 'f': if ( literal("false") ) return value(false); break;
        case 'n': if ( literal("null") )  return value();      break;
        default:
            if ( text_[pos_] == '-' || (text_[pos_] >= '0' && text_[pos_] <= '9') )
                return number();
    }

    return fail("json: unexpected character");
}

}

///-----------------------------------------------------------------------------
///
std::string json::encode
(
    const value &val                ///< value to encode
)
{
    std::string out;
    put_value(out, val);
    return out;
}

///-----------------------------------------------------------------------------
///
std::optional<value> json::decode
(
    std::string_view text,          ///< JSON text
    const decode_limits &limits,    ///< limits to enforce
    std::string *err                ///< receives an error description on failure (optional)
)
noexcept
{
    try
    {
        if ( text.size() > limits.max_total )
        {
            if ( err ) *err = "json: input larger than the limit";
            return std::nullopt;
        }

        parser p(text.data(), text.size(), limits);
        auto result = p.item(0);

        if ( result && !p.finished() )
        {
            if ( err ) *err = "json: trailing text after the value";
            return std::nullopt;
        }

        if ( !result && err )
            *err = p.error();

        return result;
    }
    catch (...)
    {
        if ( err ) *err = "json: out of memory";
        return std::nullopt;
    }
}

///-----------------------------------------------------------------------------
///
std::optional<value> json::decode
(
    const uint8_t *data,            ///< JSON text as bytes
    size_t len,                     ///< length in bytes
    const decode_limits &limits,    ///< limits to enforce
    std::string *err                ///< receives an error description on failure (optional)
)
noexcept
{
    return decode(std::string_view(reinterpret_cast<const char*>(data), len), limits, err);
}
