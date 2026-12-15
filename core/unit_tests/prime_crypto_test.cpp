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

#include <catch2/catch_test_macros.hpp>

#include <prime_crypto.h>
#include <prime_hmac_authenticator.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

using namespace prime;

// ────────────────────────────────────────────────────────────────────────────────
// Helpers
// ────────────────────────────────────────────────────────────────────────────────

static std::string to_hex(const uint8_t* data, size_t len)
{
    std::string out;
    char buf[3];
    for (size_t i = 0; i < len; ++i)
    {
        std::snprintf(buf, sizeof(buf), "%02x", data[i]);
        out += buf;
    }
    return out;
}

static std::string to_hex(const crypto::digest& d)
{
    return to_hex(d.data(), d.size());
}

static const uint8_t* bytes(const std::string& s)
{
    return reinterpret_cast<const uint8_t*>(s.data());
}

// ────────────────────────────────────────────────────────────────────────────────
// SHA-256 (FIPS 180-4 / NIST examples)
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("SHA-256 matches the NIST test vectors", "[crypto][sha256]")
{
    REQUIRE(to_hex(crypto::sha256::hash(bytes(""), 0)) ==
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    REQUIRE(to_hex(crypto::sha256::hash(bytes("abc"), 3)) ==
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    const std::string m448 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    REQUIRE(to_hex(crypto::sha256::hash(bytes(m448), m448.size())) ==
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    const std::string m896 = "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
                             "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    REQUIRE(to_hex(crypto::sha256::hash(bytes(m896), m896.size())) ==
            "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
}

TEST_CASE("SHA-256 of one million 'a' fed in uneven pieces", "[crypto][sha256]")
{
    const std::string million(1000000, 'a');
    crypto::sha256 h;

    for (size_t pos = 0; pos < million.size(); pos += 997)
        h.update(bytes(million) + pos, std::min<size_t>(997, million.size() - pos));

    REQUIRE(to_hex(h.finish()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("SHA-256 reset starts a fresh hash", "[crypto][sha256]")
{
    crypto::sha256 h;
    h.update(bytes("garbage"), 7);
    h.reset();
    h.update(bytes("abc"), 3);
    REQUIRE(to_hex(h.finish()) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

// ────────────────────────────────────────────────────────────────────────────────
// HMAC-SHA256 (RFC 4231 test cases 1-7)
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("HMAC-SHA256 matches RFC 4231", "[crypto][hmac]")
{
    struct vector_case { std::vector<uint8_t> key; std::vector<uint8_t> data; std::string mac; };

    auto text = [](const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); };

    std::vector<uint8_t> key4;
    for (uint8_t b = 1; b <= 25; ++b) key4.push_back(b);

    const std::vector<vector_case> cases =
    {
        { std::vector<uint8_t>(20, 0x0b), text("Hi There"),
          "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7" },
        { text("Jefe"), text("what do ya want for nothing?"),
          "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843" },
        { std::vector<uint8_t>(20, 0xaa), std::vector<uint8_t>(50, 0xdd),
          "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe" },
        { key4, std::vector<uint8_t>(50, 0xcd),
          "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b" },
        { std::vector<uint8_t>(131, 0xaa), text("Test Using Larger Than Block-Size Key - Hash Key First"),
          "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54" },
        { std::vector<uint8_t>(131, 0xaa),
          text("This is a test using a larger than block-size key and a larger than block-size data. "
               "The key needs to be hashed before being used by the HMAC algorithm."),
          "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2" },
    };

    for (const auto& c : cases)
    {
        const auto mac = crypto::hmac_sha256::mac(c.key.data(), c.key.size(), c.data.data(), c.data.size());
        REQUIRE(to_hex(mac) == c.mac);
    }

    // Test case 5: output truncated to 128 bits
    const std::vector<uint8_t> key5(20, 0x0c);
    const auto mac5 = crypto::hmac_sha256::mac(key5.data(), key5.size(), bytes("Test With Truncation"), 20);
    REQUIRE(to_hex(mac5.data(), 16) == "a3b6167473100ee06e0c796c2955552b");
}

TEST_CASE("HMAC-SHA256 prepared key gives the same result on repeated use", "[crypto][hmac]")
{
    const crypto::hmac_sha256 prepared(bytes("Jefe"), 4);
    const std::string msg = "what do ya want for nothing?";

    for (int i = 0; i < 3; ++i)
        REQUIRE(to_hex(prepared.compute(bytes(msg), msg.size())) ==
                "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

// ────────────────────────────────────────────────────────────────────────────────
// PBKDF2-HMAC-SHA256 (RFC 7914 section 11)
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("PBKDF2-HMAC-SHA256 matches RFC 7914", "[crypto][pbkdf2]")
{
    uint8_t out[64];

    crypto::pbkdf2_hmac_sha256(bytes("passwd"), 6, bytes("salt"), 4, 1, out, sizeof(out));
    REQUIRE(to_hex(out, sizeof(out)) ==
            "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
            "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");

    crypto::pbkdf2_hmac_sha256(bytes("Password"), 8, bytes("NaCl"), 4, 80000, out, sizeof(out));
    REQUIRE(to_hex(out, sizeof(out)) ==
            "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"
            "a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d");
}

// ────────────────────────────────────────────────────────────────────────────────
// Utilities
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("constant_time_equal and secure_wipe", "[crypto][util]")
{
    const uint8_t a[4] = {1, 2, 3, 4};
    const uint8_t b[4] = {1, 2, 3, 4};
    const uint8_t c[4] = {1, 2, 3, 5};

    REQUIRE(crypto::constant_time_equal(a, b, 4));
    REQUIRE_FALSE(crypto::constant_time_equal(a, c, 4));
    REQUIRE(crypto::constant_time_equal(a, c, 3));

    uint8_t secret[8] = {9, 9, 9, 9, 9, 9, 9, 9};
    crypto::secure_wipe(secret, sizeof(secret));
    for (uint8_t v : secret)
        REQUIRE(v == 0);
}

// ────────────────────────────────────────────────────────────────────────────────
// hmac_authenticator
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("hmac_authenticator signs and verifies frames", "[crypto][authenticator]")
{
    // Key derivation is deliberately slow, so the authenticators are made once
    static hmac_authenticator alice("a-long-random-shared-token-for-tests");
    static hmac_authenticator bob("a-long-random-shared-token-for-tests");
    static hmac_authenticator mallory("a-different-token");

    std::vector<uint8_t> frame = {'P', 'R', 1, 1, 0xA1, 0x61, 0x61, 0x01};
    uint8_t code[hmac_authenticator::code_bytes];

    REQUIRE(alice.code_size() == 16);
    REQUIRE(alice.sign(frame.data(), frame.size(), code));

    SECTION("the same token verifies")
    {
        REQUIRE(bob.verify(frame.data(), frame.size(), code));
    }

    SECTION("a different token is rejected")
    {
        REQUIRE_FALSE(mallory.verify(frame.data(), frame.size(), code));
    }

    SECTION("an altered frame is rejected")
    {
        frame[5] ^= 0x01;
        REQUIRE_FALSE(bob.verify(frame.data(), frame.size(), code));
    }

    SECTION("an altered code is rejected")
    {
        code[15] ^= 0x80;
        REQUIRE_FALSE(bob.verify(frame.data(), frame.size(), code));
    }

    SECTION("a code doesn't carry over to another frame")
    {
        const std::vector<uint8_t> other = {'P', 'R', 1, 1, 0xA1, 0x61, 0x62, 0x02};
        REQUIRE_FALSE(bob.verify(other.data(), other.size(), code));
    }
}
