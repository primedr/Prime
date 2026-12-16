# CMakeLists.txt for prime_notification system
cmake_minimum_required(VERSION 3.20...3.28)
project(prime_notification LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ────────────────────────────────────────────────────────────────────────────────
# Find dependencies
# ────────────────────────────────────────────────────────────────────────────────

find_package(Catch2 3 REQUIRED)

# ────────────────────────────────────────────────────────────────────────────────
# Library: prime_notification (static)
# ────────────────────────────────────────────────────────────────────────────────

add_library(prime_notification STATIC)

target_sources(prime_notification PRIVATE
    # Headers (included for IDEs/intellisense)
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_carrier.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_carrier.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_connection.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_frame.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_notification.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_loopback.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_network_engine.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_notification.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_package.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_receiver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_remote_transport.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_topic.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_transport.h

    # Sources
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_carrier.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_connection.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_frame.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_loopback.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_network_engine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_notification.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_remote_transport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_topic.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src/prime_transport.cpp
)

target_include_directories(prime_notification PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_notification/src
    ${CMAKE_SOURCE_DIR}/core/libs/prime_core/src
)

# prime_notification uses prime_core's services, values and codecs
target_link_libraries(prime_notification PUBLIC prime_core)

# Sharing over application transports is built in by default; turn it off to leave it out
option(PRIME_NETWORKING "Build sharing over application transports into prime_notification" ON)

if (PRIME_NETWORKING)
    target_compile_definitions(prime_notification PUBLIC PRIME_NETWORKING=1)
else()
    target_compile_definitions(prime_notification PUBLIC PRIME_NETWORKING=0)
endif()

# If you have any additional dependencies (e.g. pthread, filesystem), add them here
# target_link_libraries(prime_notification PUBLIC Threads::Threads)

# ────────────────────────────────────────────────────────────────────────────────
# Executable: Unit tests
# ────────────────────────────────────────────────────────────────────────────────

add_executable(prime_notification_unit_tests)

target_sources(prime_notification_unit_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_notification_test.cpp   # main Catch2 tests
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_notification_ext_test.cpp   # header, timestamper and ordering tests
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_network_test.cpp   # frames and sharing between stores
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_network_startup_test.cpp   # discovery, synchronisation and peers
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_network_examples_test.cpp   # the network examples' scenarios, checked
)

target_link_libraries(prime_notification_unit_tests PRIVATE
    prime_notification
    Catch2::Catch2WithMain
)

# Enable CTest integration for Catch2
include(CTest)
include(Catch)
catch_discover_tests(prime_notification_unit_tests)

# Optional: set output names / properties
#set_target_properties(prime_notification_unit_tests PROPERTIES
#    OUTPUT_NAME "prime_notification_unit_tests"
#)

# ────────────────────────────────────────────────────────────────────────────────
# Executable: Example application (prime_notication_basic.cpp)
# ────────────────────────────────────────────────────────────────────────────────

add_executable(prime_notification_basic)

target_sources(prime_notification_basic PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/basic/src/prime_notification_basic.cpp
)

target_link_libraries(prime_notification_basic PRIVATE
    prime_notification
)

set_target_properties(prime_notification_basic PROPERTIES
    OUTPUT_NAME "prime_notification_basic"
)

# ────────────────────────────────────────────────────────────────────────────────
# Executable: Example application (prime_notication_robust.cpp)
# ────────────────────────────────────────────────────────────────────────────────

add_executable(prime_notification_robust)

target_sources(prime_notification_robust PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/robust/src/prime_notification_robust.cpp
)

target_link_libraries(prime_notification_robust PRIVATE
    prime_notification
)

set_target_properties(prime_notification_robust PROPERTIES
    OUTPUT_NAME "prime_notification_robust"
)

# ────────────────────────────────────────────────────────────────────────────────
# Executable: Example application (prime_notication_performance.cpp)
# ────────────────────────────────────────────────────────────────────────────────

add_executable(prime_notification_performance)

target_sources(prime_notification_performance PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/performance/src/prime_notification_performance.cpp
)

target_link_libraries(prime_notification_performance PRIVATE
    prime_notification
)

set_target_properties(prime_notification_performance PROPERTIES
    OUTPUT_NAME "prime_notification_performance"
)

# ────────────────────────────────────────────────────────────────────────────────
# Executables: network example applications (built when PRIME_NETWORKING is ON)
#   network_basic        two stores sharing a carrier over loopback
#   network_startup      a late joiner discovering peers and synchronising
#   network_reconnect    closing and reopening a transport, the offline queue, late arrivals
#   network_auth         a basic authenticator, then hmac_authenticator and a wrong token
#   network_performance  throughput and latency over loopback, local cost of a transport
# ────────────────────────────────────────────────────────────────────────────────

set(PRIME_NETWORK_EXAMPLES network_basic network_startup network_reconnect network_auth network_performance)

if (PRIME_NETWORKING)
    foreach(example IN LISTS PRIME_NETWORK_EXAMPLES)
        add_executable(prime_notification_${example})

        target_sources(prime_notification_${example} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/apps/${example}/src/prime_notification_${example}.cpp
        )

        target_link_libraries(prime_notification_${example} PRIVATE
            prime_notification
        )

        set_target_properties(prime_notification_${example} PROPERTIES
            OUTPUT_NAME "prime_notification_${example}"
        )
    endforeach()
endif()

# ────────────────────────────────────────────────────────────────────────────────
# Tests: run each example application under CTest (each must exit with status 0)
# ────────────────────────────────────────────────────────────────────────────────

add_test(NAME prime_notification_basic COMMAND prime_notification_basic)
add_test(NAME prime_notification_robust COMMAND prime_notification_robust)
add_test(NAME prime_notification_performance COMMAND prime_notification_performance)

if (PRIME_NETWORKING)
    foreach(example IN LISTS PRIME_NETWORK_EXAMPLES)
        add_test(NAME prime_notification_${example} COMMAND prime_notification_${example})
    endforeach()
endif()

# ────────────────────────────────────────────────────────────────────────────────
# Optional: install targets (uncomment if needed)
# ────────────────────────────────────────────────────────────────────────────────
# install(TARGETS prime_notification
#     ARCHIVE DESTINATION lib
#     LIBRARY DESTINATION lib
#     RUNTIME DESTINATION bin
# )
# install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/
#     DESTINATION include/prime
#     FILES_MATCHING PATTERN "*.h"
# )
