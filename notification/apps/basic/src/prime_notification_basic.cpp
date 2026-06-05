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

#include "prime_notification.h"
#include <atomic>
#include <iomanip>
#include <iostream>
#include <mutex>

// Number of callbacks expected from the dispatch section. Only on_simple_data and
// on_container_data decrement this — 5 total: float, int, list, map, mixmap.
// The "a topic" dispatch fires print_out callbacks which do not count.
std::atomic<int> clbk_cnt { 5 };

// Single mutex serialising all console output across the main thread and both carrier threads.
// Without this, output from concurrent dispatch callbacks on term#1 and term#2 interleaves.
std::mutex cout_mtx;

/// @brief Convenience RAII guard that locks cout_mtx and flushes on release.
///
struct cout_lock
{
    std::lock_guard<std::mutex> lock_;  ///< held for the lifetime of this guard
    cout_lock() : lock_(cout_mtx) {}
};


/// @brief Callback function for handling prime::packages
///
void print_out ( const prime::package &pkg )
{
    cout_lock guard;
    std::cout << "  [free fn] timestamp : " << pkg.header().timestamp << "\n\n";
}

/// @brief A generic example class that contains prime::package callbacks.
///
struct Foo //: public prime::receiver
{
    /// @brief Default Constructor — registers all callbacks on construction.
    Foo ()
    {
        prime::notification &pn = prime::notification::default_instance();

        // Bind the class method Foo::print_out to term#1 / "a topic"
        pn.bind("term#1", "a topic",    prime::make_handle(&Foo::print_out,        *this));
        // Bind the class method Foo::on_simple_data to term#2 / "float data"
        pn.bind("term#2", "float data", prime::make_handle(&Foo::on_simple_data,   *this));
        // Bind the class method Foo::on_simple_data to term#1 / "int data"
        pn.bind("term#1", "int data",   prime::make_handle(&Foo::on_simple_data,   *this));
        // Bind the class method Foo::on_container_data to term#2 / "list data"
        pn.bind("term#2", "list data",  prime::make_handle(&Foo::on_container_data, *this));
        // Bind the class method Foo::on_container_data to term#1 / "map data"
        pn.bind("term#1", "map data",   prime::make_handle(&Foo::on_container_data, *this));
        // Bind the class method Foo::on_container_data to term#1 / "mixmap data"
        pn.bind("term#1", "mixmap data",prime::make_handle(&Foo::on_container_data, *this));
    }

    /// @brief Callback method — prints the package timestamp.
    ///
    void print_out ( const prime::package &pkg )
    {
        cout_lock guard;
        std::cout << "  [Foo] timestamp : " << pkg.header().timestamp << "\n\n";
    }

    /// @brief Callback method for simple scalar payloads (float, int).
    ///
    void on_simple_data ( const prime::package &pkg )
    {
        const auto& hdr = pkg.header();

        try
        {
            cout_lock guard;
            std::cout << "  [" << hdr.carrier << " / " << hdr.topic << "] timestamp : " << hdr.timestamp << "\n";

            if ( hdr.topic == "float data" )
            {
                std::cout << "  float: " << std::fixed << std::setprecision(2) << pkg.content<float>() << "\n\n";
            }
            else if ( hdr.topic == "int data" )
            {
                std::cout << "  int: " << pkg.content<int>() << "\n\n";
            }
        }
        catch (const std::runtime_error& e)
        {
            cout_lock guard;
            std::cout << "  Type error: " << e.what() << "\n\n";
        }

        --clbk_cnt;
    }

    /// @brief Callback method for container payloads (list, map, mixed map).
    ///
    void on_container_data ( const prime::package &pkg )
    {
        const auto& hdr = pkg.header();

        try
        {
            cout_lock guard;
            std::cout << "  [" << hdr.carrier << " / " << hdr.topic << "] timestamp : " << hdr.timestamp << "\n";

            if ( hdr.topic == "list data" )
            {
                const std::list<int> &data = pkg.content<std::list<int>>();
                std::cout << "  list: ";
                for ( const auto &entry : data )
                    std::cout << entry << ' ';
                std::cout << "\n\n";
            }
            else if ( hdr.topic == "map data" )
            {
                const std::map<int,std::string> &data = pkg.content<std::map<int,std::string>>();
                std::cout << "  map: ";
                for ( const auto &entry : data )
                    std::cout << entry.first << ":" << entry.second << "  ";
                std::cout << "\n\n";
            }
            else if ( hdr.topic == "mixmap data" )
            {
                const std::map<std::string,prime::any> &data = pkg.content<std::map<std::string,prime::any>>();

                const int                 &first  = prime::any_cast<const int&>              (data.at("first"));
                const float               &second = prime::any_cast<const float&>            (data.at("second"));
                const std::vector<double> &third  = prime::any_cast<const std::vector<double>&>(data.at("third"));

                std::cout << "  mixed map:"
                          << "  first:"  << first
                          << "  second:" << std::fixed << std::setprecision(2) << second
                          << "  third:"  << std::defaultfloat << third[0] << "," << third[1] << "," << third[2] << "," << third[3]
                          << "\n\n";
            }
        }
        catch (const std::runtime_error& e)
        {
            cout_lock guard;
            std::cout << "  Type error: " << e.what() << "\n\n";
        }

        --clbk_cnt;
    }
};

Foo foo;    ///< global Foo instance — registered on construction before main() runs


///-----------------------------------------------------------------------------
/// Main entry point to the executable
///
int main
(
    int argc,   ///< number of command-line arguments
    char **argv ///< pointer to the command-line arguments list
)
{
    std::cout << "prime::notification example\n\n";

    prime::notification &pn = prime::notification::default_instance();

    // Bind the global free function print_out to term#1 / "a topic".
    // Note: this binding does not decrement clbk_cnt so is not counted in the dispatch wait.
    pn.bind("term#1", "a topic", prime::make_handle(print_out));

    // Enable history on both carriers so history_list() has data to display.
    pn.history_active("term#1", true);
    pn.history_active("term#2", true);
    pn.history_limit("term#1", 0);    // unlimited for this demo
    pn.history_limit("term#2", 0);

    // Setup payload data

    float float_tpc = 5.f;
    int   int_tpc   = 10;
    std::list<int>            list_tpc = { 0,1,2,3,4,5,6,7,8,9 };
    std::map<int,std::string> map_tpc  = { {0,"zero"},{1,"one"},{2,"two"},{3,"three"},{4,"four"},{5,"five"} };
    std::map<std::string,prime::any> mix_tpc =
    {
        { "first",  3                          },
        { "second", 4.f                        },
        { "third",  std::vector<double>{0.,1.,2.,3.} }
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Demonstrate forwarding (synchronous).
    // Each forward() call blocks until all receivers on that topic have returned,
    // so the output below always appears in the exact order of the forward() calls.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── forwarding (synchronous) ──────────────────────────────────\n\n";

    pn.forward("term#1", "a topic");                    // → Foo::print_out + free print_out
    pn.forward("term#2", "float data", float_tpc);      // → Foo::on_simple_data
    pn.forward("term#1", "int data",   int_tpc);        // → Foo::on_simple_data
    pn.forward("term#2", "list data",  list_tpc);       // → Foo::on_container_data
    pn.forward("term#1", "map data",   map_tpc);        // → Foo::on_container_data
    pn.forward("term#1", "mixmap data",mix_tpc);        // → Foo::on_container_data

    // All forward callbacks have completed by this point.

    // ─────────────────────────────────────────────────────────────────────────
    // Demonstrate dispatching (asynchronous).
    // Each dispatch() enqueues and returns immediately. The callbacks run on the
    // carrier's background thread. We reset clbk_cnt and wait for all 6 to fire
    // before printing the dispatch-complete banner and moving on.
    //
    // The two carriers (term#1, term#2) have independent threads so their
    // callbacks may interleave with each other — all console output is serialised
    // via cout_mtx so individual callback output blocks are never torn.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── dispatching (asynchronous) ────────────────────────────────\n"
              << "   note: ordering between term#1 and term#2 is non-deterministic\n\n";

    clbk_cnt = 5;   // reset for dispatch section (5 dispatches to counting receivers)

    pn.dispatch("term#1", "a topic");                   // → Foo::print_out + free print_out (not counted)
    pn.dispatch("term#2", "float data", float_tpc);     // → Foo::on_simple_data      (counted)
    pn.dispatch("term#1", "int data",   int_tpc);       // → Foo::on_simple_data      (counted)
    pn.dispatch("term#2", "list data",  list_tpc);      // → Foo::on_container_data   (counted)
    pn.dispatch("term#1", "map data",   map_tpc);       // → Foo::on_container_data   (counted)
    pn.dispatch("term#1", "mixmap data",mix_tpc);       // → Foo::on_container_data   (counted)

    // Wait for all dispatch callbacks to complete (or 3-second safety timeout).

    int milli = 0;
    while ( clbk_cnt > 0 )
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        milli += 10;
        if ( milli > 3000 )
        {
            std::cout << "\n[warning] dispatch wait timed out with " << clbk_cnt << " callbacks remaining\n";
            break;
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Retrieve and display history.
    // Both forward and dispatch calls are recorded. We display the mixmap data
    // history from term#1 — there should be two entries (one forward, one dispatch).
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── history (term#1 / mixmap data) ────────────────────────────\n\n";

    prime::package_list hlst = pn.history_list("term#1", "mixmap data");
    int cnt = 1;

    for ( const auto &pkg : hlst )
    {
        const std::map<std::string,prime::any> &data = pkg.content<std::map<std::string,prime::any>>();

        const int                 &first  = prime::any_cast<const int&>              (data.at("first"));
        const float               &second = prime::any_cast<const float&>            (data.at("second"));
        const std::vector<double> &third  = prime::any_cast<const std::vector<double>&>(data.at("third"));

        std::cout << "  msg " << cnt
                  << "  carrier:"   << pkg.header().carrier
                  << "  topic:"     << pkg.header().topic
                  << "  timestamp:" << pkg.header().timestamp << "\n"
                  << "  first:"  << first
                  << "  second:" << std::fixed << std::setprecision(2) << second
                  << "  third:"  << std::defaultfloat << third[0] << "," << third[1] << "," << third[2] << "," << third[3]
                  << "\n\n";
        ++cnt;
    }

    std::cout << "── done ──────────────────────────────────────────────────────\n";

    return 0;
}
