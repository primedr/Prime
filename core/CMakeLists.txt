# CMakeLists.txt for prime_core system
cmake_minimum_required(VERSION 3.20...3.28)
project(prime_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ────────────────────────────────────────────────────────────────────────────────
# Find dependencies
# ────────────────────────────────────────────────────────────────────────────────

find_package(Catch2 3 REQUIRED)

# ────────────────────────────────────────────────────────────────────────────────
# Library: prime_core (static)
# ────────────────────────────────────────────────────────────────────────────────

add_library( prime_core STATIC)

target_sources(prime_core PRIVATE
    # Headers (included for IDEs/intellisense)
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_any.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_cbor.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_codec.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_codec.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_crypto.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_handle.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_hmac_authenticator.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_json.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_queue.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_services.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_threadpool.h
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_threadpool.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_value.h

    # Sources
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_cbor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_codec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_crypto.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_hmac_authenticator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_json.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_services.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_threadpool.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src/prime_value.cpp
)

target_include_directories(prime_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/prime_core/src
)

# If you have any additional dependencies (e.g. pthread, filesystem), add them here
# target_link_libraries(prime_core PUBLIC Threads::Threads)

# ────────────────────────────────────────────────────────────────────────────────
# Executable: Unit tests
# ────────────────────────────────────────────────────────────────────────────────

add_executable(prime_core_unit_tests)

target_sources(prime_core_unit_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_threadpool_test.cpp   # threadpool tests
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_value_test.cpp        # prime::value tests
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_cbor_test.cpp         # CBOR encoding tests
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_json_test.cpp         # JSON encoding tests
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_codec_test.cpp        # payload codec registry tests
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_crypto_test.cpp       # SHA-256, HMAC, PBKDF2 and authenticator tests
    ${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/prime_services_test.cpp    # timestamper and transport settings tests
)

target_link_libraries(prime_core_unit_tests PRIVATE
    prime_core
    Catch2::Catch2WithMain
)

set_target_properties(prime_core_unit_tests PROPERTIES
    OUTPUT_NAME "prime_core_unit_tests"
)

# Enable CTest integration for Catch2
include(CTest)
include(Catch)
catch_discover_tests(prime_core_unit_tests)

# ────────────────────────────────────────────────────────────────────────────────
# Executable: Example application (prime_threadpool_basic.cpp)
# ────────────────────────────────────────────────────────────────────────────────

add_executable(prime_threadpool_basic)

target_sources(prime_threadpool_basic PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/basic/src/prime_threadpool_basic.cpp
)

target_link_libraries(prime_threadpool_basic PRIVATE
    prime_core
)

set_target_properties(prime_threadpool_basic PROPERTIES
    OUTPUT_NAME "prime_threadpool_basic"
)

# ────────────────────────────────────────────────────────────────────────────────
# Executable: Example application (prime_threadpool_robust.cpp)
# ────────────────────────────────────────────────────────────────────────────────

add_executable(prime_threadpool_robust)

target_sources(prime_threadpool_robust PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/robust/src/prime_threadpool_robust.cpp
)

target_link_libraries(prime_threadpool_robust PRIVATE
    prime_core
)

set_target_properties(prime_threadpool_robust PROPERTIES
    OUTPUT_NAME "prime_threadpool_robust"
)

# ────────────────────────────────────────────────────────────────────────────────
# Executable: Example application (prime_threadpool_performance.cpp)
# ────────────────────────────────────────────────────────────────────────────────

add_executable(prime_threadpool_performance)

target_sources(prime_threadpool_performance PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/performance/src/prime_threadpool_performance.cpp
)

target_link_libraries(prime_threadpool_performance PRIVATE
    prime_core
)

set_target_properties(prime_threadpool_performance PROPERTIES
    OUTPUT_NAME "prime_threadpool_performance"
)

# ────────────────────────────────────────────────────────────────────────────────
# Tests: run each example application under CTest (each must exit with status 0)
# ────────────────────────────────────────────────────────────────────────────────

add_test(NAME prime_threadpool_basic COMMAND prime_threadpool_basic)
add_test(NAME prime_threadpool_robust COMMAND prime_threadpool_robust)
add_test(NAME prime_threadpool_performance COMMAND prime_threadpool_performance)

# ────────────────────────────────────────────────────────────────────────────────
# Optional: install targets (uncomment if needed)
# ────────────────────────────────────────────────────────────────────────────────
# install(TARGETS prime_core
#     ARCHIVE DESTINATION lib
#     LIBRARY DESTINATION lib
#     RUNTIME DESTINATION bin
# )
# install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/
#     DESTINATION include/prime
#     FILES_MATCHING PATTERN "*.h"
# )
