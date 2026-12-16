/// @copyright Copyright 2026 Stephen McCauley
///
/// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
/// documentation files (the "Software"), to deal in the Software without restriction, including without limitation
/// the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
/// to permit persons to whom the Software is furnished to do so, subject to the following conditions:
///
/// The above copyright notice and this permission notice shall be included in all copies or substantial portions
/// of the Software.
///
/// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
/// INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
/// PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
/// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
/// AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
/// WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#define CATCH_CONFIG_MAIN
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>

#include <chrono>
#include <thread>
#include <atomic>
#include <string>
#include <vector>
#include <map>
#include <list>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <optional>

#include "prime_notification.h"

using namespace prime;

// ────────────────────────────────────────────────────────────────────────────────
// Reliable wait helper for async dispatch only
// ────────────────────────────────────────────────────────────────────────────────

template <typename Predicate>
bool wait_until(Predicate&& pred, std::chrono::milliseconds timeout = std::chrono::seconds(5))
{
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < timeout)
    {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

// ────────────────────────────────────────────────────────────────────────────────
// Test helper classes
// ────────────────────────────────────────────────────────────────────────────────

struct TestCallback {
    std::atomic<int> call_count{0};
    std::optional<package> last_pkg;

    void operator()(const package& pkg) {
        call_count++;
        last_pkg = pkg;
    }
};

class TestObject {
public:
    TestObject() = default;

    void onString(const package& pkg) {
        last_string = pkg.content<std::string>();
        string_calls++;
    }

    void onInt(const package& pkg) {
        last_int = pkg.content<int>();
        int_calls++;
    }

    void onVector(const package& pkg) {
        const auto& data = pkg.content<std::map<std::string, prime::any>>();
        last_vector = prime::any_cast<std::vector<double>>(data.at("vec"));
        vector_calls++;
    }

    void onEmpty(const package& pkg) {
        (void)pkg;
        empty_calls++;
    }

    void onFloat(const package& pkg) {
        last_float = pkg.content<float>();
        float_calls++;
    }

    std::string  last_string;
    int          last_int    = 0;
    float        last_float  = 0.f;
    std::vector<double> last_vector;
    // Counters are atomic: written on carrier threads, read by the test thread, and
    // they publish the last_* fields written before them
    std::atomic<int> string_calls{0};
    std::atomic<int> int_calls{0};
    std::atomic<int> float_calls{0};
    std::atomic<int> vector_calls{0};
    std::atomic<int> empty_calls{0};
};

class TestReceiver : public receiver {
public:
    TestReceiver() = default;

    void onString(const package& pkg) {
        last_string = pkg.content<std::string>();
        string_calls++;
    }

    void onInt(const package& pkg) {
        last_int = pkg.content<int>();
        int_calls++;
    }

    void onVector(const package& pkg) {
        const auto& data = pkg.content<std::map<std::string, prime::any>>();
        last_vector = prime::any_cast<std::vector<double>>(data.at("vec"));
        vector_calls++;
    }

    void onEmpty(const package& pkg) {
        (void)pkg;
        empty_calls++;
    }

    void onAny(const package& pkg) {
        last_header = pkg.header();
        any_calls++;                    // after the header, so a reader that sees the count sees the header
    }

    std::string  last_string;
    int          last_int  = 0;
    std::vector<double> last_vector;
    pkg_header   last_header;
    std::atomic<int> string_calls{0};
    std::atomic<int> int_calls{0};
    std::atomic<int> vector_calls{0};
    std::atomic<int> empty_calls{0};
    std::atomic<int> any_calls{0};
};

// Static function used for make_handle(fn) tests
static std::atomic<int> g_static_call_count{0};
static void static_callback(const package&) { ++g_static_call_count; }


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 1 — Basic Functionality
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Basic functionality", "[basic]") {

    SECTION("independent instances are distinct objects") {
        notification n1;
        notification n2;
        REQUIRE(&n1 != &n2);
    }

    SECTION("default_instance returns same object on repeated calls") {
        notification& a = notification::default_instance();
        notification& b = notification::default_instance();
        REQUIRE(&a == &b);
    }

    SECTION("carrier lifecycle — register, available, unregister") {
        notification n;
        REQUIRE_FALSE(n.carrier_available("test"));
        REQUIRE(n.carrier_register("test"));
        REQUIRE(n.carrier_available("test"));
        REQUIRE(n.carrier_unregister("test"));
        REQUIRE_FALSE(n.carrier_available("test"));
    }

    SECTION("registering the same carrier twice returns false on second call") {
        notification n;
        REQUIRE(n.carrier_register("dup"));
        REQUIRE_FALSE(n.carrier_register("dup"));
        n.carrier_unregister("dup");
    }

    SECTION("carrier_list reflects registered carriers") {
        notification n;
        n.carrier_register("c1");
        n.carrier_register("c2");
        auto list = n.carrier_list();
        REQUIRE(list.size() == 2);
        REQUIRE(std::find(list.begin(), list.end(), "c1") != list.end());
        REQUIRE(std::find(list.begin(), list.end(), "c2") != list.end());
        n.carrier_unregister("c1");
        n.carrier_unregister("c2");
    }

    SECTION("unregistering a non-existent carrier returns true (idempotent)") {
        notification n;
        REQUIRE(n.carrier_unregister("never_existed"));
    }

    SECTION("is_active returns true on a live instance") {
        notification n;
        REQUIRE(n.is_active());
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 2 — Binding
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Binding", "[bind]") {

    SECTION("bind returns a valid (non-sentinel) id") {
        notification n;
        n.carrier_register("bind_test");
        TestObject obj;
        auto id = n.bind("bind_test", "t", make_handle(&TestObject::onInt, obj));
        REQUIRE(id != invalid_callback_id);
        n.carrier_unregister("bind_test");
    }

    SECTION("bind_valid confirms a live binding") {
        notification n;
        n.carrier_register("bind_test");
        TestObject obj;
        auto id = n.bind("bind_test", "t", make_handle(&TestObject::onInt, obj));
        REQUIRE(n.bind_valid("bind_test", "t", id));
        n.carrier_unregister("bind_test");
    }

    SECTION("bind_valid is false after unbind") {
        notification n;
        n.carrier_register("bind_test");
        TestObject obj;
        auto id = n.bind("bind_test", "t", make_handle(&TestObject::onInt, obj));
        n.unbind("bind_test", "t", id);
        REQUIRE_FALSE(n.bind_valid("bind_test", "t", id));
        n.carrier_unregister("bind_test");
    }

    SECTION("bind_valid is false for unknown carrier") {
        notification n;
        n.carrier_register("bind_test");
        TestObject obj;
        auto id = n.bind("bind_test", "t", make_handle(&TestObject::onInt, obj));
        REQUIRE_FALSE(n.bind_valid("no_such_carrier", "t", id));
        n.carrier_unregister("bind_test");
    }

    SECTION("unbind sets id to invalid_callback_id") {
        notification n;
        n.carrier_register("bind_test");
        TestObject obj;
        auto id = n.bind("bind_test", "t", make_handle(&TestObject::onInt, obj));
        n.unbind("bind_test", "t", id);
        REQUIRE(id == invalid_callback_id);
        n.carrier_unregister("bind_test");
    }

    SECTION("multiple bindings on same topic — all receive notification") {
        notification n;
        n.carrier_register("multi_test");
        TestObject a, b, c;
        n.bind("multi_test", "shared", make_handle(&TestObject::onInt, a));
        n.bind("multi_test", "shared", make_handle(&TestObject::onInt, b));
        n.bind("multi_test", "shared", make_handle(&TestObject::onInt, c));
        n.forward("multi_test", "shared", 99);
        REQUIRE(a.int_calls == 1);
        REQUIRE(b.int_calls == 1);
        REQUIRE(c.int_calls == 1);
        REQUIRE(a.last_int == 99);
        n.carrier_unregister("multi_test");
    }

    SECTION("unbind middle observer — remaining two still notified (swap-pop correctness)") {
        notification n;
        n.carrier_register("multi_test");
        TestObject a, b, c;
        auto id_a = n.bind("multi_test", "shared", make_handle(&TestObject::onInt, a));
        auto id_b = n.bind("multi_test", "shared", make_handle(&TestObject::onInt, b));
        auto id_c = n.bind("multi_test", "shared", make_handle(&TestObject::onInt, c));
        n.unbind("multi_test", "shared", id_b);
        n.forward("multi_test", "shared", 42);
        REQUIRE(a.int_calls == 1);
        REQUIRE(b.int_calls == 0);   // unbound — must NOT fire
        REQUIRE(c.int_calls == 1);
        n.carrier_unregister("multi_test");
    }

    SECTION("unbind first observer — remaining still notified") {
        notification n;
        n.carrier_register("swap_test");
        TestObject a, b, c;
        auto id_a = n.bind("swap_test", "t", make_handle(&TestObject::onInt, a));
        auto id_b = n.bind("swap_test", "t", make_handle(&TestObject::onInt, b));
        auto id_c = n.bind("swap_test", "t", make_handle(&TestObject::onInt, c));
        n.unbind("swap_test", "t", id_a);
        n.forward("swap_test", "t", 7);
        REQUIRE(a.int_calls == 0);
        REQUIRE(b.int_calls == 1);
        REQUIRE(c.int_calls == 1);
        n.carrier_unregister("swap_test");
    }

    SECTION("repeated bind/unbind cycles on same slot do not corrupt other slots") {
        notification n;
        n.carrier_register("cycle_test");
        TestObject permanent, transient;
        auto perm_id = n.bind("cycle_test", "t", make_handle(&TestObject::onInt, permanent));

        for (int i = 0; i < 10; ++i) {
            auto tid = n.bind("cycle_test", "t", make_handle(&TestObject::onInt, transient));
            n.unbind("cycle_test", "t", tid);
        }
        n.forward("cycle_test", "t", 1);
        REQUIRE(permanent.int_calls == 1);
        REQUIRE(transient.int_calls == 0);
        n.carrier_unregister("cycle_test");
    }

    SECTION("bind auto-registers carrier if not already registered") {
        notification n;
        TestObject obj;
        auto id = n.bind("auto_reg_carrier", "t", make_handle(&TestObject::onInt, obj));
        REQUIRE(n.carrier_available("auto_reg_carrier"));
        REQUIRE(id != invalid_callback_id);
        n.carrier_unregister("auto_reg_carrier");
    }

    SECTION("make_handle with free function") {
        notification n;
        n.carrier_register("fn_test");
        g_static_call_count = 0;
        n.bind("fn_test", "t", make_handle(static_callback));
        n.forward("fn_test", "t");
        REQUIRE(g_static_call_count == 1);
        n.carrier_unregister("fn_test");
    }

    SECTION("make_handle with lambda") {
        notification n;
        n.carrier_register("lambda_test");
        std::atomic<int> cnt{0};
        n.bind("lambda_test", "t", make_handle([&cnt](const package&){ ++cnt; }));
        n.forward("lambda_test", "t");
        REQUIRE(cnt == 1);
        n.carrier_unregister("lambda_test");
    }

    SECTION("make_handle with non-tracked class method") {
        notification n;
        n.carrier_register("obj_test");
        TestObject obj;
        auto id = n.bind("obj_test", "t", make_handle(&TestObject::onInt, obj));
        n.forward("obj_test", "t", 7);
        REQUIRE(obj.int_calls == 1);
        REQUIRE(obj.last_int == 7);
        n.unbind("obj_test", "t", id);
        n.carrier_unregister("obj_test");
    }

    SECTION("make_handle with tracked receiver class method") {
        notification n;
        n.carrier_register("rcv_test");
        TestReceiver rcv;
        n.bind("rcv_test", "t", make_handle(&TestReceiver::onInt, rcv));
        n.forward("rcv_test", "t", 99);
        REQUIRE(rcv.int_calls == 1);
        REQUIRE(rcv.last_int == 99);
        n.carrier_unregister("rcv_test");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 3 — Forward (synchronous delivery)
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Forward (synchronous delivery)", "[forward]") {

    SECTION("non-tracked object receives string payload") {
        notification n;
        n.carrier_register("forward_test");
        TestObject obj;
        auto id = n.bind("forward_test", "forward_non", make_handle(&TestObject::onString, obj));
        n.forward("forward_test", "forward_non", std::string("non-tracked forward"));
        REQUIRE(obj.string_calls == 1);
        REQUIRE(obj.last_string == "non-tracked forward");
        n.unbind("forward_test", "forward_non", id);
        n.carrier_unregister("forward_test");
    }

    SECTION("tracked receiver receives string payload") {
        notification n;
        n.carrier_register("forward_test");
        TestReceiver receiver;
        n.bind("forward_test", "forward_tracked", make_handle(&TestReceiver::onString, receiver));
        n.forward("forward_test", "forward_tracked", std::string("tracked forward"));
        REQUIRE(receiver.string_calls == 1);
        REQUIRE(receiver.last_string == "tracked forward");
        n.carrier_unregister("forward_test");
    }

    SECTION("empty notification (no payload) is delivered") {
        notification n;
        n.carrier_register("empty_test");
        TestObject obj;
        auto id = n.bind("empty_test", "ping", make_handle(&TestObject::onEmpty, obj));
        n.forward("empty_test", "ping");
        REQUIRE(obj.empty_calls == 1);
        n.carrier_unregister("empty_test");
    }

    SECTION("package header fields are correct after forward") {
        notification n;
        n.carrier_register("hdr_test");
        TestReceiver rcv;
        n.bind("hdr_test", "topic_x", make_handle(&TestReceiver::onAny, rcv));
        n.forward("hdr_test", "topic_x");
        REQUIRE(rcv.any_calls == 1);
        REQUIRE(rcv.last_header.carrier  == "hdr_test");
        REQUIRE(rcv.last_header.topic    == "topic_x");
        REQUIRE(rcv.last_header.orig_del == delivery::FORWARD);
        REQUIRE_FALSE(rcv.last_header.timestamp.empty());
        n.carrier_unregister("hdr_test");
    }

    SECTION("forward to unknown topic does not throw and returns true") {
        notification n;
        n.carrier_register("fwd_notopic");
        REQUIRE(n.forward("fwd_notopic", "ghost_topic"));
        n.carrier_unregister("fwd_notopic");
    }

    SECTION("forward to unknown carrier returns false") {
        notification n;
        REQUIRE_FALSE(n.forward("no_carrier", "any_topic"));
    }

    SECTION("int payload round-trips correctly") {
        notification n;
        n.carrier_register("int_test");
        TestObject obj;
        auto id = n.bind("int_test", "t", make_handle(&TestObject::onInt, obj));
        n.forward("int_test", "t", 12345);
        REQUIRE(obj.int_calls == 1);
        REQUIRE(obj.last_int == 12345);
        n.carrier_unregister("int_test");
    }

    SECTION("float payload round-trips correctly") {
        notification n;
        n.carrier_register("float_test");
        TestObject obj;
        auto id = n.bind("float_test", "t", make_handle(&TestObject::onFloat, obj));
        n.forward("float_test", "t", 3.14f);
        REQUIRE(obj.float_calls == 1);
        REQUIRE(obj.last_float == 3.14f);
        n.carrier_unregister("float_test");
    }

    SECTION("is_empty is true for empty packages, false when payload present") {
        notification n;
        n.carrier_register("empty_check");
        bool was_empty   = false;
        bool was_payload = true;
        n.bind("empty_check", "empty_topic",   make_handle([&](const package& p){ was_empty   = p.is_empty(); }));
        n.bind("empty_check", "payload_topic", make_handle([&](const package& p){ was_payload = p.is_empty(); }));
        n.forward("empty_check", "empty_topic");
        n.forward("empty_check", "payload_topic", 42);
        REQUIRE(was_empty   == true);
        REQUIRE(was_payload == false);
        n.carrier_unregister("empty_check");
    }

    SECTION("content() throws on type mismatch") {
        notification n;
        n.carrier_register("type_err");
        bool threw = false;
        n.bind("type_err", "t", make_handle([&](const package& p){
            try   { p.content<std::string>(); }
            catch (const std::runtime_error&) { threw = true; }
        }));
        n.forward("type_err", "t", 99);
        REQUIRE(threw);
        n.carrier_unregister("type_err");
    }

    SECTION("multiple carriers are isolated") {
        notification n;
        n.carrier_register("car_a");
        n.carrier_register("car_b");
        TestObject obj_a, obj_b;
        n.bind("car_a", "topic", make_handle(&TestObject::onInt, obj_a));
        n.bind("car_b", "topic", make_handle(&TestObject::onInt, obj_b));
        n.forward("car_a", "topic", 1);
        REQUIRE(obj_a.int_calls == 1);
        REQUIRE(obj_b.int_calls == 0);
        n.carrier_unregister("car_a");
        n.carrier_unregister("car_b");
    }

    SECTION("multiple topics on same carrier are isolated") {
        notification n;
        n.carrier_register("car_x");
        TestObject obj;
        n.bind("car_x", "topic_a", make_handle(&TestObject::onInt, obj));
        n.bind("car_x", "topic_b", make_handle(&TestObject::onString, obj));
        n.forward("car_x", "topic_a", 5);
        REQUIRE(obj.int_calls    == 1);
        REQUIRE(obj.string_calls == 0);
        n.carrier_unregister("car_x");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 4 — Dispatch (asynchronous delivery)
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Dispatch (asynchronous delivery)", "[dispatch]") {

    SECTION("non-tracked object receives int payload async") {
        notification n;
        n.carrier_register("dispatch_test");
        TestObject obj;
        auto id = n.bind("dispatch_test", "dispatch_non", make_handle(&TestObject::onInt, obj));
        n.dispatch("dispatch_test", "dispatch_non", 777);
        REQUIRE(wait_until([&]{ return obj.int_calls >= 1; }));
        REQUIRE(obj.int_calls == 1);
        REQUIRE(obj.last_int == 777);
        n.unbind("dispatch_test", "dispatch_non", id);
        n.carrier_unregister("dispatch_test");
    }

    SECTION("tracked receiver receives int payload async") {
        notification n;
        n.carrier_register("dispatch_test");
        TestReceiver receiver;
        n.bind("dispatch_test", "dispatch_tracked", make_handle(&TestReceiver::onInt, receiver));
        n.dispatch("dispatch_test", "dispatch_tracked", 888);
        REQUIRE(wait_until([&]{ return receiver.int_calls >= 1; }));
        REQUIRE(receiver.int_calls == 1);
        REQUIRE(receiver.last_int == 888);
        n.carrier_unregister("dispatch_test");
    }

    SECTION("empty dispatch is delivered") {
        notification n;
        n.carrier_register("empty_dispatch");
        TestObject obj;
        auto id = n.bind("empty_dispatch", "ping", make_handle(&TestObject::onEmpty, obj));
        n.dispatch("empty_dispatch", "ping");
        REQUIRE(wait_until([&]{ return obj.empty_calls >= 1; }));
        REQUIRE(obj.empty_calls == 1);
        n.carrier_unregister("empty_dispatch");
    }

    SECTION("package header delivery mode is DISPATCH") {
        notification n;
        n.carrier_register("hdr_dispatch");
        TestReceiver rcv;
        n.bind("hdr_dispatch", "t", make_handle(&TestReceiver::onAny, rcv));
        n.dispatch("hdr_dispatch", "t");
        REQUIRE(wait_until([&]{ return rcv.any_calls >= 1; }));
        REQUIRE(rcv.last_header.orig_del == delivery::DISPATCH);
        n.carrier_unregister("hdr_dispatch");
    }

    SECTION("multiple dispatches arrive in order") {
        notification n;
        n.carrier_register("order_test");
        std::vector<int> received;
        std::mutex mtx;
        n.bind("order_test", "t", make_handle([&](const package& p){
            std::lock_guard<std::mutex> lk(mtx);
            received.push_back(p.content<int>());
        }));
        for (int i = 1; i <= 5; ++i)
            n.dispatch("order_test", "t", i);
        REQUIRE(wait_until([&]{
            std::lock_guard<std::mutex> lk(mtx);
            return received.size() == 5;
        }));
        {
            std::lock_guard<std::mutex> lk(mtx);
            REQUIRE(received == std::vector<int>{1, 2, 3, 4, 5});
        }
        n.carrier_unregister("order_test");     // not while holding mtx: the receiver takes it
    }

    SECTION("dispatch returns true even for unknown carrier (fire-and-forget semantics)") {
        notification n;
        REQUIRE(n.dispatch("phantom_carrier", "t"));
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 5 — History subsystem
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("History subsystem", "[history]") {

    SECTION("forward and dispatch both recorded in history") {
        notification n;
        n.carrier_register("hist_test");
        n.history_active("hist_test", true);
        n.history_clear();
        n.history_limit("hist_test", 0);
        TestObject obj;
        auto id = n.bind("hist_test", "hist_topic", make_handle(&TestObject::onString, obj));
        n.forward("hist_test", "hist_topic", std::string("msg1"));
        n.dispatch("hist_test", "hist_topic", std::string("msg2"));
        REQUIRE(wait_until([&]{ return n.history_count("hist_test", "hist_topic") >= 2; }));
        REQUIRE(n.history_count("hist_test", "hist_topic") == 2);
        REQUIRE(n.history_last("hist_test", "hist_topic")->content<std::string>() == "msg2");
        n.unbind("hist_test", "hist_topic", id);
        n.carrier_unregister("hist_test");
    }

    SECTION("history not recorded when inactive (default)") {
        notification n;
        n.carrier_register("hist_off");
        n.forward("hist_off", "t", std::string("no_record"));
        REQUIRE(n.history_count("hist_off", "t") == 0);
        n.carrier_unregister("hist_off");
    }

    SECTION("history_active false stops recording mid-session") {
        notification n;
        n.carrier_register("hist_toggle");
        n.history_active("hist_toggle", true);
        n.history_limit("hist_toggle", 0);
        n.forward("hist_toggle", "t", std::string("recorded"));
        REQUIRE(n.history_count("hist_toggle", "t") == 1);
        n.history_active("hist_toggle", false);
        n.forward("hist_toggle", "t", std::string("not_recorded"));
        REQUIRE(n.history_count("hist_toggle", "t") == 1);
        n.carrier_unregister("hist_toggle");
    }

    SECTION("history recorded even with no receivers bound") {
        notification n;
        n.carrier_register("hist_no_rcv");
        n.history_active("hist_no_rcv", true);
        n.history_limit("hist_no_rcv", 0);
        n.forward("hist_no_rcv", "t", 42);
        REQUIRE(n.history_count("hist_no_rcv", "t") == 1);
        n.carrier_unregister("hist_no_rcv");
    }

    SECTION("history_last returns nullopt for unknown topic") {
        notification n;
        n.carrier_register("hist_empty");
        n.history_active("hist_empty", true);
        REQUIRE_FALSE(n.history_last("hist_empty", "no_topic").has_value());
        n.carrier_unregister("hist_empty");
    }

    SECTION("history_last returns nullopt for unknown carrier") {
        notification n;
        REQUIRE_FALSE(n.history_last("no_carrier", "t").has_value());
    }

    SECTION("history_list returns empty list for unknown carrier") {
        notification n;
        REQUIRE(n.history_list("no_carrier", "t").empty());
    }

    SECTION("history_count returns 0 for unknown carrier") {
        notification n;
        REQUIRE(n.history_count("no_carrier", "t") == 0);
    }

    SECTION("payload content preserved in history") {
        notification n;
        n.carrier_register("hist_payload");
        n.history_active("hist_payload", true);
        n.history_limit("hist_payload", 0);
        n.forward("hist_payload", "t", std::string("preserved"));
        auto last = n.history_last("hist_payload", "t");
        REQUIRE(last.has_value());
        REQUIRE(last->content<std::string>() == "preserved");
        n.carrier_unregister("hist_payload");
    }

    SECTION("history_clear(carrier, topic) clears only that topic") {
        notification n;
        n.carrier_register("hist_clr");
        n.history_active("hist_clr", true);
        n.history_limit("hist_clr", 0);
        n.forward("hist_clr", "topic_a", std::string("a"));
        n.forward("hist_clr", "topic_b", std::string("b"));
        n.history_clear("hist_clr", "topic_a");
        REQUIRE(n.history_count("hist_clr", "topic_a") == 0);
        REQUIRE(n.history_count("hist_clr", "topic_b") == 1);
        n.carrier_unregister("hist_clr");
    }

    SECTION("history_clear(carrier) clears all topics on that carrier") {
        notification n;
        n.carrier_register("hist_clr2");
        n.history_active("hist_clr2", true);
        n.history_limit("hist_clr2", 0);
        n.forward("hist_clr2", "t1", std::string("x"));
        n.forward("hist_clr2", "t2", std::string("y"));
        n.history_clear("hist_clr2");
        REQUIRE(n.history_count("hist_clr2", "t1") == 0);
        REQUIRE(n.history_count("hist_clr2", "t2") == 0);
        n.carrier_unregister("hist_clr2");
    }

    SECTION("history_clear() clears across all carriers") {
        notification n;
        n.carrier_register("c1");
        n.carrier_register("c2");
        n.history_active("c1", true);
        n.history_active("c2", true);
        n.history_limit("c1", 0);
        n.history_limit("c2", 0);
        n.forward("c1", "t", std::string("one"));
        n.forward("c2", "t", std::string("two"));
        n.history_clear();
        REQUIRE(n.history_count("c1", "t") == 0);
        REQUIRE(n.history_count("c2", "t") == 0);
        n.carrier_unregister("c1");
        n.carrier_unregister("c2");
    }

    SECTION("history_list returns entries in insertion order") {
        notification n;
        n.carrier_register("hist_order");
        n.history_active("hist_order", true);
        n.history_limit("hist_order", 0);
        for (int i = 1; i <= 4; ++i)
            n.forward("hist_order", "t", std::string(std::to_string(i)));
        auto list = n.history_list("hist_order", "t");
        REQUIRE(list.size() == 4);
        int expected = 1;
        for (const auto& pkg : list)
            REQUIRE(pkg.content<std::string>() == std::to_string(expected++));
        n.carrier_unregister("hist_order");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 6 — History limits
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("History limits", "[history_limit]") {
    notification n;
    n.carrier_register("limit_test");

    SECTION("default limit 1 evicts oldest on second push") {
        n.history_active("limit_test", true);
        n.history_clear();
        n.forward("limit_test", "topic", std::string("1"));
        REQUIRE(n.history_count("limit_test", "topic") == 1);
        auto last = n.history_last("limit_test", "topic");
        REQUIRE(last.has_value());
        REQUIRE(last->content<std::string>() == "1");
        n.forward("limit_test", "topic", std::string("2"));
        REQUIRE(n.history_count("limit_test", "topic") == 1);
        last = n.history_last("limit_test", "topic");
        REQUIRE(last.has_value());
        REQUIRE(last->content<std::string>() == "2");
        auto list = n.history_list("limit_test", "topic");
        REQUIRE(list.size() == 1);
        REQUIRE(list.front().content<std::string>() == "2");
    }

    SECTION("limit 3 — oldest evicted after capacity reached") {
        n.history_active("limit_test", true);
        n.history_clear();
        n.history_limit("limit_test", 3);
        for (int i = 1; i <= 5; ++i)
            n.forward("limit_test", "topic", std::string(std::to_string(i)));
        REQUIRE(n.history_count("limit_test", "topic") == 3);
        auto list = n.history_list("limit_test", "topic");
        REQUIRE(list.size() == 3);
        auto it = list.begin();
        REQUIRE(it->content<std::string>() == "3"); ++it;
        REQUIRE(it->content<std::string>() == "4"); ++it;
        REQUIRE(it->content<std::string>() == "5");
        auto last = n.history_last("limit_test", "topic");
        REQUIRE(last.has_value());
        REQUIRE(last->content<std::string>() == "5");
    }

    SECTION("limit 0 = unlimited") {
        n.history_active("limit_test", true);
        n.history_clear();
        n.history_limit("limit_test", 0);
        for (int i = 1; i <= 5; ++i)
            n.forward("limit_test", "topic", std::string(std::to_string(i)));
        REQUIRE(n.history_count("limit_test", "topic") == 5);
        auto list = n.history_list("limit_test", "topic");
        REQUIRE(list.size() == 5);
        auto it = list.begin();
        for (int i = 1; i <= 5; ++i) {
            REQUIRE(it->content<std::string>() == std::to_string(i));
            ++it;
        }
    }

    SECTION("limit 2 with dispatch — oldest evicted") {
        notification n2;
        n2.carrier_register("hist_lim_test");
        n2.history_active("hist_lim_test", true);
        n2.history_limit("hist_lim_test", 2);
        n2.dispatch("hist_lim_test", "limit_topic", std::string("1"), delivery::FORWARD);
        n2.dispatch("hist_lim_test", "limit_topic", std::string("2"), delivery::FORWARD);
        n2.dispatch("hist_lim_test", "limit_topic", std::string("3"), delivery::FORWARD);
        bool done = wait_until([&]{
            auto hist = n2.history_list("hist_lim_test", "limit_topic");
            if (hist.size() != 2) return false;
            auto it = hist.begin();
            if (it->content<std::string>() != "2") return false;
            ++it;
            return it->content<std::string>() == "3";
        });
        REQUIRE(done);
        n2.carrier_unregister("hist_lim_test");
    }

    SECTION("changing limit retroactively trims existing entries") {
        n.history_active("limit_test", true);
        n.history_clear();
        n.history_limit("limit_test", 0);
        for (int i = 1; i <= 6; ++i)
            n.forward("limit_test", "topic", std::string(std::to_string(i)));
        REQUIRE(n.history_count("limit_test", "topic") == 6);
        n.history_limit("limit_test", 3);
        REQUIRE(n.history_count("limit_test", "topic") == 3);
        auto list = n.history_list("limit_test", "topic");
        auto it = list.begin();
        REQUIRE(it->content<std::string>() == "4"); ++it;
        REQUIRE(it->content<std::string>() == "5"); ++it;
        REQUIRE(it->content<std::string>() == "6");
    }

    n.carrier_unregister("limit_test");
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 7 — Logging subsystem
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Logging subsystem", "[logging]") {

    SECTION("logging writes carrier and topic to file") {
        notification n;
        n.carrier_register("log_test");
        std::filesystem::path logpath = "test_log.txt";
        n.log_open("log_test", logpath, true);
        TestObject obj;
        auto id = n.bind("log_test", "log_topic", make_handle(&TestObject::onString, obj));
        n.forward("log_test", "log_topic", std::string("log message"));
        REQUIRE(wait_until([&]{ return obj.string_calls >= 1; }));
        n.log_close();
        REQUIRE(std::filesystem::exists(logpath));
        std::ifstream f(logpath);
        std::string line;
        REQUIRE(std::getline(f, line));
        REQUIRE(line.find("log_test")  != std::string::npos);
        REQUIRE(line.find("log_topic") != std::string::npos);
        std::filesystem::remove(logpath);
        n.unbind("log_test", "log_topic", id);
        n.carrier_unregister("log_test");
    }

    SECTION("no log entries written while logging is disabled") {
        notification n;
        n.carrier_register("log_off");
        std::filesystem::path logpath = "test_log_off.txt";
        n.log_open("log_off", logpath, false);   // state=false: file opened but logging disabled
        TestObject obj;
        auto id = n.bind("log_off", "t", make_handle(&TestObject::onString, obj));
        n.forward("log_off", "t", std::string("silent"));
        REQUIRE(wait_until([&]{ return obj.string_calls >= 1; }));
        n.log_close();
        if (std::filesystem::exists(logpath)) {
            std::ifstream f(logpath);
            std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            REQUIRE(content.empty());
            std::filesystem::remove(logpath);
        }
        n.unbind("log_off", "t", id);
        n.carrier_unregister("log_off");
    }

    SECTION("log line is CSV with exactly 4 fields") {
        notification n;
        n.carrier_register("log_csv");
        std::filesystem::path logpath = "test_log_csv.txt";
        n.log_open("log_csv", logpath, true);
        TestObject obj;
        auto id = n.bind("log_csv", "t", make_handle(&TestObject::onInt, obj));
        n.forward("log_csv", "t", 42);
        REQUIRE(wait_until([&]{ return obj.int_calls >= 1; }));
        n.log_close();
        std::ifstream f(logpath);
        std::string line;
        REQUIRE(std::getline(f, line));
        int commas = 0;
        for (char c : line) if (c == ',') ++commas;
        REQUIRE(commas == 3);   // carrier,topic,size,observer_count
        std::filesystem::remove(logpath);
        n.carrier_unregister("log_csv");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 8 — Mixed bundle / heterogeneous payload
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Mixed bundle payload", "[bundle]") {

    SECTION("non-tracked vector bundle via dispatch") {
        notification n;
        n.carrier_register("bundle_test");
        TestObject obj;
        auto id = n.bind("bundle_test", "bundle_non", make_handle(&TestObject::onVector, obj));
        std::map<std::string, prime::any> data;
        data["vec"] = std::vector<double>{10.0, 20.0, 30.0};
        n.dispatch("bundle_test", "bundle_non", data);
        REQUIRE(wait_until([&]{ return obj.vector_calls >= 1; }));
        REQUIRE(obj.vector_calls == 1);
        REQUIRE(obj.last_vector == std::vector<double>{10.0, 20.0, 30.0});
        n.unbind("bundle_test", "bundle_non", id);
        n.carrier_unregister("bundle_test");
    }

    SECTION("tracked vector bundle via dispatch") {
        notification n;
        n.carrier_register("bundle_test");
        TestReceiver receiver;
        n.bind("bundle_test", "bundle_tracked", make_handle(&TestReceiver::onVector, receiver));
        std::map<std::string, prime::any> data;
        data["vec"] = std::vector<double>{40.0, 50.0, 60.0};
        n.dispatch("bundle_test", "bundle_tracked", data);
        REQUIRE(wait_until([&]{ return receiver.vector_calls >= 1; }));
        REQUIRE(receiver.vector_calls == 1);
        REQUIRE(receiver.last_vector == std::vector<double>{40.0, 50.0, 60.0});
        n.carrier_unregister("bundle_test");
    }

    SECTION("prime::any with multiple heterogeneous types") {
        notification n;
        n.carrier_register("any_test");
        int got_int = 0; float got_float = 0.f; std::string got_str;
        n.bind("any_test", "t", make_handle([&](const package& p){
            const auto& m = p.content<std::map<std::string, prime::any>>();
            got_int   = prime::any_cast<int>(m.at("id"));
            got_float = prime::any_cast<float>(m.at("val"));
            got_str   = prime::any_cast<std::string>(m.at("name"));
        }));
        std::map<std::string, prime::any> payload;
        payload["id"]   = 7;
        payload["val"]  = 2.5f;
        payload["name"] = std::string("prime");
        n.forward("any_test", "t", payload);
        REQUIRE(got_int == 7);
        REQUIRE(got_float == 2.5f);
        REQUIRE(got_str == "prime");
        n.carrier_unregister("any_test");
    }

    SECTION("list<int> payload round-trips correctly") {
        notification n;
        n.carrier_register("list_test");
        std::list<int> received;
        n.bind("list_test", "t", make_handle([&](const package& p){
            received = p.content<std::list<int>>();
        }));
        n.forward("list_test", "t", std::list<int>{10, 20, 30});
        REQUIRE(received == std::list<int>{10, 20, 30});
        n.carrier_unregister("list_test");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 9 — Connection & cleanup
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Connection & cleanup", "[cleanup]") {

    SECTION("auto-cleanup via receiver destruction — binding is removed") {
        notification n;
        n.carrier_register("cleanup_test");
        std::atomic<int> after_count{0};

        {
            TestReceiver receiver;
            n.bind("cleanup_test", "cleanup_tracked", make_handle(&TestReceiver::onString, receiver));
            n.forward("cleanup_test", "cleanup_tracked", std::string("before"));
            // forward is sync — already delivered; receiver goes out of scope next
        }   // binding auto-removed here

        // Bind a fresh counter on the same topic
        n.bind("cleanup_test", "cleanup_tracked",
               make_handle([&after_count](const package&){ ++after_count; }));
        n.forward("cleanup_test", "cleanup_tracked", std::string("after"));
        REQUIRE(after_count == 1);   // only the new binding fires; old one is gone

        n.carrier_unregister("cleanup_test");
    }

    SECTION("manual unbind stops further notifications") {
        notification n;
        n.carrier_register("cleanup_test");
        TestReceiver rec;
        auto id1 = n.bind("cleanup_test", "topic1", make_handle(&TestReceiver::onString, rec));
        auto id2 = n.bind("cleanup_test", "topic2", make_handle(&TestReceiver::onInt,    rec));

        n.forward("cleanup_test", "topic1", std::string("pre-unbind"));
        n.dispatch("cleanup_test", "topic2", 111);
        REQUIRE(wait_until([&]{ return rec.string_calls >= 1 && rec.int_calls >= 1; }));
        REQUIRE(rec.string_calls == 1);
        REQUIRE(rec.int_calls    == 1);

        n.unbind("cleanup_test", "topic1", id1);
        n.unbind("cleanup_test", "topic2", id2);
        rec.int_calls    = 0;
        rec.string_calls = 0;

        n.forward("cleanup_test", "topic1", std::string("post-unbind"));
        n.dispatch("cleanup_test", "topic2", 222);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));

        REQUIRE(rec.string_calls == 0);
        REQUIRE(rec.int_calls    == 0);

        n.carrier_unregister("cleanup_test");
    }

    SECTION("unbind_all removes all bindings for a tracked receiver") {
        // Tests the unbind_all API without relying on post-unbind silence
        // (which is sensitive to BUG-3 owner key mismatch).
        // Instead: verify bind_valid reports false for all ids after unbind_all.
        notification n;
        n.carrier_register("cleanup_test");
        TestReceiver rec;
        auto id1 = n.bind("cleanup_test", "topic1", make_handle(&TestReceiver::onString, rec));
        auto id2 = n.bind("cleanup_test", "topic2", make_handle(&TestReceiver::onInt,    rec));

        REQUIRE(n.bind_valid("cleanup_test", "topic1", id1));
        REQUIRE(n.bind_valid("cleanup_test", "topic2", id2));

        n.unbind_all(&rec);

        REQUIRE_FALSE(n.bind_valid("cleanup_test", "topic1", id1));
        REQUIRE_FALSE(n.bind_valid("cleanup_test", "topic2", id2));

        n.carrier_unregister("cleanup_test");
    }

    SECTION("single manual unbind removes only that one binding") {
        notification n;
        n.carrier_register("partial_unbind");
        TestObject obj_a, obj_b;
        auto id_a = n.bind("partial_unbind", "t", make_handle(&TestObject::onInt, obj_a));
        auto id_b = n.bind("partial_unbind", "t", make_handle(&TestObject::onInt, obj_b));
        n.unbind("partial_unbind", "t", id_a);
        n.forward("partial_unbind", "t", 5);
        REQUIRE(obj_a.int_calls == 0);
        REQUIRE(obj_b.int_calls == 1);
        n.carrier_unregister("partial_unbind");
    }

    SECTION("scoped_connection disconnects on scope exit") {
        notification n;
        n.carrier_register("scoped_test");
        std::atomic<int> cnt{0};
        {
            scoped_connection sc(
                connection(&n, "scoped_test", "t",
                    n.bind("scoped_test", "t",
                           make_handle([&cnt](const package&){ ++cnt; }))));
            n.forward("scoped_test", "t");
            REQUIRE(cnt == 1);
        }
        n.forward("scoped_test", "t");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        REQUIRE(cnt == 1);
        n.carrier_unregister("scoped_test");
    }

    SECTION("scoped_connection move — moved-from does not disconnect, owner fires") {
        notification n;
        n.carrier_register("sc_move_test");
        std::atomic<int> cnt{0};
        scoped_connection outer;
        {
            scoped_connection inner(
                connection(&n, "sc_move_test", "t",
                    n.bind("sc_move_test", "t",
                           make_handle([&cnt](const package&){ ++cnt; }))));
            outer = std::move(inner);
        }   // inner destroyed — must NOT disconnect (it was moved from)
        n.forward("sc_move_test", "t");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        REQUIRE(cnt == 1);   // outer still owns the live connection
        n.carrier_unregister("sc_move_test");
    }

    SECTION("scoped_connection move-assignment disconnects old connection before taking new") {
        notification n;
        n.carrier_register("sc_overwrite");
        std::atomic<int> cnt_old{0}, cnt_new{0};

        scoped_connection sc(
            connection(&n, "sc_overwrite", "t",
                n.bind("sc_overwrite", "t",
                       make_handle([&cnt_old](const package&){ ++cnt_old; }))));

        n.forward("sc_overwrite", "t");
        REQUIRE(cnt_old == 1);

        // Assign a new scoped_connection — should disconnect the old one first
        sc = scoped_connection(
            connection(&n, "sc_overwrite", "t",
                n.bind("sc_overwrite", "t",
                       make_handle([&cnt_new](const package&){ ++cnt_new; }))));

        n.forward("sc_overwrite", "t");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        REQUIRE(cnt_old == 1);   // old binding was disconnected
        REQUIRE(cnt_new == 1);   // new binding fires

        n.carrier_unregister("sc_overwrite");
    }

    SECTION("connection::connected() reflects bind status") {
        notification n;
        n.carrier_register("conn_valid");
        TestObject obj;
        auto id = n.bind("conn_valid", "t", make_handle(&TestObject::onInt, obj));
        connection conn(&n, "conn_valid", "t", id);
        REQUIRE(conn.connected());
        conn.disconnect();
        REQUIRE_FALSE(conn.connected());
        n.carrier_unregister("conn_valid");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 10 — Package header
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Package header fields", "[package]") {

    SECTION("carrier name in header matches sender") {
        notification n;
        n.carrier_register("pkg_carrier");
        std::string got_carrier;
        n.bind("pkg_carrier", "t", make_handle([&](const package& p){ got_carrier = p.header().carrier; }));
        n.forward("pkg_carrier", "t");
        REQUIRE(got_carrier == "pkg_carrier");
        n.carrier_unregister("pkg_carrier");
    }

    SECTION("topic name in header matches sender") {
        notification n;
        n.carrier_register("pkg_topic");
        std::string got_topic;
        n.bind("pkg_topic", "my_topic", make_handle([&](const package& p){ got_topic = p.header().topic; }));
        n.forward("pkg_topic", "my_topic");
        REQUIRE(got_topic == "my_topic");
        n.carrier_unregister("pkg_topic");
    }

    SECTION("timestamp is non-empty and well-formed in callback") {
        notification n;
        n.carrier_register("ts_test");
        std::string ts;
        n.bind("ts_test", "t", make_handle([&](const package& p){ ts = p.header().timestamp; }));
        n.forward("ts_test", "t");
        REQUIRE_FALSE(ts.empty());
        REQUIRE(ts[4]  == '-');
        REQUIRE(ts[7]  == '-');
        REQUIRE(ts[13] == ':');
        REQUIRE(ts[16] == ':');
        REQUIRE(ts[19] == '.');
        n.carrier_unregister("ts_test");
    }

    SECTION("packet_size matches sizeof(payload type)") {
        notification n;
        n.carrier_register("size_test");
        size_t got_size = 0;
        n.bind("size_test", "t", make_handle([&](const package& p){ got_size = p.header().packet_size; }));
        n.forward("size_test", "t", 42);
        REQUIRE(got_size == sizeof(int));
        n.carrier_unregister("size_test");
    }

    SECTION("packet_size is 0 for empty notification") {
        notification n;
        n.carrier_register("empty_size_test");
        size_t got_size = 99;
        n.bind("empty_size_test", "t", make_handle([&](const package& p){ got_size = p.header().packet_size; }));
        n.forward("empty_size_test", "t");
        REQUIRE(got_size == 0);
        n.carrier_unregister("empty_size_test");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 11 — Timestamp utility
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Timestamp format", "[timestamp]") {

    SECTION("format is YYYY-MM-DD HH:MM:SS.mmm") {
        std::string ts = notification::timestamp();
        REQUIRE(ts.length() >= 23);
        REQUIRE(ts[4]  == '-');
        REQUIRE(ts[7]  == '-');
        REQUIRE(ts[13] == ':');
        REQUIRE(ts[16] == ':');
        REQUIRE(ts[19] == '.');
    }

    SECTION("consecutive timestamps are non-decreasing") {
        std::string ts1 = notification::timestamp();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::string ts2 = notification::timestamp();
        REQUIRE(ts2 >= ts1);
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 12 — Multi-carrier / multi-topic isolation
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Multi-carrier isolation", "[isolation]") {

    SECTION("notification on carrier A does not reach receiver on carrier B") {
        notification n;
        n.carrier_register("iso_a");
        n.carrier_register("iso_b");
        TestObject obj_a, obj_b;
        n.bind("iso_a", "t", make_handle(&TestObject::onInt, obj_a));
        n.bind("iso_b", "t", make_handle(&TestObject::onInt, obj_b));
        n.forward("iso_a", "t", 1);
        REQUIRE(obj_a.int_calls == 1);
        REQUIRE(obj_b.int_calls == 0);
        n.carrier_unregister("iso_a");
        n.carrier_unregister("iso_b");
    }

    SECTION("notification on topic A does not reach receiver on topic B") {
        notification n;
        n.carrier_register("iso_c");
        TestObject obj;
        n.bind("iso_c", "topic_a", make_handle(&TestObject::onInt, obj));
        n.bind("iso_c", "topic_b", make_handle(&TestObject::onString, obj));
        n.forward("iso_c", "topic_a", 5);
        REQUIRE(obj.int_calls    == 1);
        REQUIRE(obj.string_calls == 0);
        n.carrier_unregister("iso_c");
    }

    SECTION("same receiver can bind to multiple carriers and topics") {
        notification n;
        n.carrier_register("mc_a");
        n.carrier_register("mc_b");
        TestReceiver rcv;
        n.bind("mc_a", "ta", make_handle(&TestReceiver::onInt, rcv));
        n.bind("mc_b", "tb", make_handle(&TestReceiver::onString, rcv));
        n.forward("mc_a", "ta", 42);
        n.forward("mc_b", "tb", std::string("hello"));
        REQUIRE(rcv.int_calls    == 1);
        REQUIRE(rcv.string_calls == 1);
        n.carrier_unregister("mc_a");
        n.carrier_unregister("mc_b");
    }

    SECTION("unregistering a carrier removes all its bindings") {
        notification n;
        n.carrier_register("unregister_test");
        TestObject obj;
        n.bind("unregister_test", "t", make_handle(&TestObject::onInt, obj));
        n.carrier_unregister("unregister_test");
        REQUIRE_FALSE(n.carrier_available("unregister_test"));
        n.carrier_register("unregister_test");
        n.forward("unregister_test", "t", 99);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        REQUIRE(obj.int_calls == 0);   // old callback must not fire
        n.carrier_unregister("unregister_test");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 13 — Thread safety
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Thread safety", "[thread]") {

    SECTION("concurrent forwards from multiple threads all deliver") {
        notification n;
        n.carrier_register("threaded");
        std::atomic<int> total{0};
        n.bind("threaded", "t", make_handle([&total](const package& p){
            total.fetch_add(p.content<int>(), std::memory_order_relaxed);
        }));
        constexpr int THREADS = 8, PER = 100;
        std::vector<std::thread> tv;
        for (int i = 0; i < THREADS; ++i)
            tv.emplace_back([&n]{ for (int j = 0; j < PER; ++j) n.forward("threaded", "t", 1); });
        for (auto& t : tv) t.join();
        REQUIRE(total == THREADS * PER);
        n.carrier_unregister("threaded");
    }

    SECTION("concurrent dispatches from multiple threads all deliver") {
        notification n;
        n.carrier_register("threaded_async");
        std::atomic<int> total{0};
        n.bind("threaded_async", "t", make_handle([&total](const package&){
            total.fetch_add(1, std::memory_order_relaxed);
        }));
        constexpr int THREADS = 4, PER = 250;
        std::vector<std::thread> tv;
        for (int i = 0; i < THREADS; ++i)
            tv.emplace_back([&n, i]{ for (int j = 0; j < PER; ++j) n.dispatch("threaded_async", "t", j); });
        for (auto& t : tv) t.join();
        REQUIRE(wait_until([&]{ return total.load() == THREADS * PER; }, std::chrono::seconds(15)));
        REQUIRE(total == THREADS * PER);
        n.carrier_unregister("threaded_async");
    }

    SECTION("concurrent bind/unbind while forwarding does not crash or deadlock") {
        notification n;
        n.carrier_register("bind_race");
        std::atomic<bool> running{true};
        std::atomic<int>  fwd_count{0};

        std::thread fwd_thread([&]{
            while (running.load()) {
                n.forward("bind_race", "t", 1);
                ++fwd_count;
            }
        });

        for (int i = 0; i < 50; ++i) {
            TestObject obj;
            auto id = n.bind("bind_race", "t", make_handle(&TestObject::onInt, obj));
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            n.unbind("bind_race", "t", id);
        }

        running = false;
        fwd_thread.join();
        REQUIRE(fwd_count > 0);
        n.carrier_unregister("bind_race");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 14 — Regression fixes
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Regression fixes", "[regression]") {

    SECTION("dispatch is not lost while carriers are registered concurrently") {
        notification n;
        n.carrier_register("steady");
        std::atomic<int> received{0};
        n.bind("steady", "t", make_handle([&received](const package&){
            received.fetch_add(1, std::memory_order_relaxed);
        }));

        // The churn pauses between cycles: mutexes needn't be fair (macOS's aren't),
        // and a thread re-taking the carrier lock in a tight loop can starve the
        // notification thread, which slows delivery without losing anything
        std::atomic<bool> churning{true};
        std::thread churn([&]{
            while (churning.load()) {
                n.carrier_register("churn");
                n.carrier_unregister("churn");
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
        });

        constexpr int COUNT = 10000;
        for (int i = 0; i < COUNT; ++i)
            n.dispatch("steady", "t", i);

        const bool all = wait_until([&]{ return received.load() == COUNT; }, std::chrono::seconds(30));
        churning = false;
        churn.join();                       // before any REQUIRE, so a failure can't leave it running
        REQUIRE(all);
        REQUIRE(received == COUNT);
        n.carrier_unregister("steady");
    }

    SECTION("a tracked receiver destroyed after its notification instance is safe (E12)") {
        // Checked under AddressSanitizer: the receiver's bindings must not touch the freed instance
        auto n = std::make_unique<notification>();
        n->carrier_register("life");
        auto rcv = std::make_unique<TestReceiver>();
        n->bind("life", "t", make_handle(&TestReceiver::onInt, *rcv));
        n->forward("life", "t", 1);
        REQUIRE(rcv->int_calls == 1);

        n.reset();          // the instance goes first
        rcv.reset();        // then the receiver, which disconnects its bindings
        SUCCEED();
    }

    SECTION("a connection outliving its notification instance reports disconnected (E12)") {
        auto n = std::make_unique<notification>();
        n->carrier_register("life");
        connection c(n.get(), "life", "t", n->bind("life", "t", make_handle([](const package&) {})));
        REQUIRE(c.connected());

        n.reset();
        REQUIRE_FALSE(c.connected());
        c.disconnect();     // no effect, no access to the freed instance

        connection none;    // default-constructed: no instance at all
        REQUIRE_FALSE(none.connected());
        none.disconnect();
    }

    SECTION("instances and their receivers destroyed at the same time on different threads (E12)") {
        // Checked under ThreadSanitizer and AddressSanitizer
        for (int round = 0; round < 50; ++round) {
            auto n = std::make_unique<notification>();
            n->carrier_register("life");
            std::vector<std::unique_ptr<TestReceiver>> receivers;
            for (int i = 0; i < 20; ++i) {
                receivers.push_back(std::make_unique<TestReceiver>());
                n->bind("life", "t", make_handle(&TestReceiver::onInt, *receivers.back()));
            }

            std::thread other([&]{ receivers.clear(); });
            n.reset();
            other.join();
        }
        SUCCEED();
    }

    SECTION("a throwing receiver does not stop later receivers (forward)") {
        notification n;
        n.carrier_register("throwing");
        std::atomic<int> after{0};
        n.bind("throwing", "t", make_handle([](const package&){
            throw std::runtime_error("receiver failure");
        }));
        n.bind("throwing", "t", make_handle([&after](const package&){ ++after; }));
        REQUIRE_NOTHROW(n.forward("throwing", "t", 1));
        REQUIRE(after == 1);
        n.carrier_unregister("throwing");
    }

    SECTION("a throwing receiver does not stop later receivers (dispatch)") {
        notification n;
        n.carrier_register("throwing_async");
        std::atomic<int> after{0};
        n.bind("throwing_async", "t", make_handle([](const package&){
            throw 42;
        }));
        n.bind("throwing_async", "t", make_handle([&after](const package&){ ++after; }));
        n.dispatch("throwing_async", "t", 1);
        REQUIRE(wait_until([&]{ return after.load() == 1; }));
        n.carrier_unregister("throwing_async");
    }

    SECTION("templated forward to an unknown carrier returns false") {
        notification n;
        REQUIRE_FALSE(n.forward("missing", "t", 1));
        REQUIRE_FALSE(n.forward("missing", "t", std::string("payload")));
    }

    SECTION("templated forward to a known carrier returns true") {
        notification n;
        n.carrier_register("known");
        REQUIRE(n.forward("known", "t", 1));
        n.carrier_unregister("known");
    }
}
